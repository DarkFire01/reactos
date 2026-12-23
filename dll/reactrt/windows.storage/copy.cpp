/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.Streams.RandomAccessStream copy helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.storage.hpp"

namespace
{
    using CopyOperation = rt::AsyncOperation<WsCopyOperation>;

    constexpr UINT32 CopyChunk = 0x10000;
    constexpr ULONG CopyFlushes = 0x1;
    constexpr ULONG CopyCloses = 0x2;

    /* Progress goes out at most this often, in milliseconds */
    constexpr ULONGLONG CopyProgressInterval = 200;

    /* Waits for a flush and turns a flush that reports false into a failure */
    HRESULT
    FlushAndWait(
        _In_ wss::IOutputStream *Target) noexcept
    {
        rt::ComPtr<IInspectable> Started;
        rt::ComPtr<WsFlushOperation> Pending;
        boolean Flushed = FALSE;

        HRESULT Status = Target->FlushAsync(Started.Put());
        if (SUCCEEDED(Status) && !Started)
            Status = E_UNEXPECTED;
        if (SUCCEEDED(Status))
            Status = Started.As(Pending);
        if (SUCCEEDED(Status))
            Status = WsWait(Pending.Get());
        if (SUCCEEDED(Status))
            Status = Pending->GetResults(&Flushed);
        if (SUCCEEDED(Status) && !Flushed)
            Status = E_FAIL;
        return Status;
    }

    /* Closes the target; a failed copy into a streamed file request fails the request instead */
    VOID
    CloseTarget(
        _In_ wss::IOutputStream *Target,
        _In_ HRESULT Status,
        _In_ UINT64 Total) noexcept
    {
        rt::ComPtr<ws::IStreamedFileDataRequest> Request;

        if (FAILED(Status) && SUCCEEDED(Target->QueryInterface(IID_PPV_ARGS(Request.Put()))))
        {
            Request->FailAndClose(Total ? ws::StreamedFileFailureMode_Incomplete : ws::StreamedFileFailureMode_Failed);
            return;
        }
        WsCloseObject(Target);
    }

    /*
     * Copies in pieces of up to 64 KB until Size bytes were asked for or a read comes back short.
     * The running total is reported no more than once per interval, counted from Started.
     */
    VOID
    RunCopy(
        _In_ CopyOperation *Copy,
        _In_ const WsAgile<wss::IInputStream> &SourceReference,
        _In_ const WsAgile<wss::IOutputStream> &TargetReference,
        _In_ UINT64 Size,
        _In_ ULONG Flags,
        _In_ ULONGLONG Started) noexcept
    {
        ULONGLONG LastReport = Started;
        bool Reported = false;
        rt::ComPtr<wss::IInputStream> Source;
        rt::ComPtr<wss::IOutputStream> Target;
        const UINT32 Chunk = Size < CopyChunk ? static_cast<UINT32>(Size) : CopyChunk;
        UINT64 Total = 0;

        HRESULT Status = SourceReference.Get(Source.Put());
        if (SUCCEEDED(Status))
            Status = TargetReference.Get(Target.Put());
        if (SUCCEEDED(Status) && (!Source || !Target))
            Status = E_UNEXPECTED;
        if (FAILED(Status))
        {
            Copy->Fail(Status);
            return;
        }

        BYTE *Buffer = static_cast<BYTE *>(LocalAlloc(LPTR, Chunk));
        if (!Buffer)
        {
            Copy->Fail(E_OUTOFMEMORY);
            return;
        }

        bool Short = false;
        for (UINT64 Asked = 0; !Short && Asked < Size; Asked += Chunk)
        {
            const UINT32 Wanted = Size - Asked < Chunk ? static_cast<UINT32>(Size - Asked) : Chunk;
            UINT32 Got = 0;
            UINT32 Put = 0;

            Status = WsSyncRead(Source.Get(), Buffer, Wanted, &Got);
            if (FAILED(Status))
                break;
            Short = Got != Wanted;
            Status = WsSyncWrite(Target.Get(), Buffer, Got, &Put);
            if (FAILED(Status))
                break;
            Status = Got != Put ? E_FAIL : S_OK;
            Total += Put;
            const ULONGLONG Now = GetTickCount64();
            if (Now - LastReport >= CopyProgressInterval)
            {
                Copy->ReportProgress(Total);
                LastReport = GetTickCount64();
                Reported = true;
            }
            if (FAILED(Status))
                break;
        }

        if (SUCCEEDED(Status) && (Flags & CopyFlushes))
            Status = FlushAndWait(Target.Get());
        if (Flags & CopyCloses)
            CloseTarget(Target.Get(), Status, Total);
        LocalFree(Buffer);

        /* The final total only follows if some progress already went out */
        if (SUCCEEDED(Status) && Reported)
            Copy->ReportProgress(Total);

        wf::AsyncStatus Now = wf::AsyncStatus_Started;
        Copy->get_Status(&Now);
        if (Now == wf::AsyncStatus_Canceled)
            Copy->ReportCanceled();
        else if (FAILED(Status))
            Copy->Fail(Status);
        else
            Copy->Complete(Total);
    }

    class RandomAccessStreamStatics final : public rt::ActivationFactory<RandomAccessStreamStatics, wss::IRandomAccessStreamStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.RandomAccessStream"; }

        STDMETHODIMP
        CopyAsync(
            wss::IInputStream *Source,
            wss::IOutputStream *Destination,
            WsCopyOperation **Operation) override
        {
            return StartCopy(Source, Destination, UINT64_MAX, 0, Operation);
        }

        STDMETHODIMP
        CopySizeAsync(
            wss::IInputStream *Source,
            wss::IOutputStream *Destination,
            UINT64 BytesToCopy,
            WsCopyOperation **Operation) override
        {
            return StartCopy(Source, Destination, BytesToCopy, 0, Operation);
        }

        STDMETHODIMP
        CopyAndCloseAsync(
            wss::IInputStream *Source,
            wss::IOutputStream *Destination,
            WsCopyOperation **Operation) override
        {
            return StartCopy(Source, Destination, UINT64_MAX, CopyFlushes | CopyCloses, Operation);
        }

    private:
        static HRESULT
        StartCopy(
            _In_opt_ wss::IInputStream *Source,
            _In_opt_ wss::IOutputStream *Destination,
            _In_ UINT64 Size,
            _In_ ULONG Flags,
            _Outptr_ WsCopyOperation **Operation) noexcept
        {
            WsAgile<wss::IInputStream> SourceReference;
            WsAgile<wss::IOutputStream> TargetReference;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Source)
                return WsReportError(E_POINTER, L"source");
            if (!Destination)
                return WsReportError(E_POINTER, L"destination");

            HRESULT Status = SourceReference.Set(Source);
            if (SUCCEEDED(Status))
                Status = TargetReference.Set(Destination);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<CopyOperation> Copy = rt::Make<CopyOperation>();
            if (!Copy)
                return E_OUTOFMEMORY;
            const ULONGLONG Started = GetTickCount64();
            Status = WsQueue([Copy, SourceReference, TargetReference, Size, Flags, Started]() {
                RunCopy(Copy.Get(), SourceReference, TargetReference, Size, Flags, Started);
            });
            if (FAILED(Status))
                return Status;
            *Operation = Copy.Detach();
            return S_OK;
        }
    };
}

HRESULT
WsCreateRandomAccessStreamFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<RandomAccessStreamStatics>(Factory);
}
