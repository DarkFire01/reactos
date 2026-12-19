#include "avc.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>

namespace Rdp
{
// CODECAPI_AVDecVideoAcceleration_H264 from the Windows SDK.
static const GUID AccelerationH264 =
{
    0xf7db8a2f, 0x4f48, 0x4ee8, {0xae, 0x31, 0x8b, 0x6e, 0xbe, 0x55, 0x8a, 0xe2}
};

static USHORT
Coordinate(
    _In_reads_(2) const BYTE *Data)
{
    return (USHORT)(Data[0] | (Data[1] << 8));
}

static bool
RegionValid(
    _In_ const Connection &State,
    _In_reads_(8) const BYTE *Rect)
{
    return Coordinate(Rect) < Coordinate(Rect + 4) &&
           Coordinate(Rect + 2) < Coordinate(Rect + 6) &&
           Coordinate(Rect + 4) <= State.Width && Coordinate(Rect + 6) <= State.Height;
}

static ULONG
Component(
    _In_ LONG Value)
{
    return Value <= 0 ? 0 : Value >= (255 << 14) ? 255 : (Value + 8192) >> 14;
}

HRESULT
CopyNv12(
    _Inout_ Connection &State,
    _In_ const FrameMask &Mask,
    _In_reads_bytes_(Length) const BYTE *Bytes,
    _In_ ULONG Length,
    _In_ ULONG Pitch,
    _In_ ULONG Rows)
{
    if (!State.Pixels || !Bytes || !Mask.Regions || !Mask.Count ||
        (Pitch & 1) || (Rows & 1) || Pitch < State.Width || Rows < State.Height ||
        (ULONGLONG)Pitch * (Rows + Rows / 2ULL) > Length)
    {
        return E_INVALIDARG;
    }

    const BYTE *Chroma = Bytes + Pitch * Rows;
    for (ULONG Index = 0; Index < Mask.Count; ++Index)
    {
        const BYTE *Rect = Mask.Regions + Index * 8;
        if (!RegionValid(State, Rect))
            return E_INVALIDARG;
        ULONG Right = Coordinate(Rect + 4);
        ULONG Bottom = Coordinate(Rect + 6);
        for (ULONG Y = Coordinate(Rect + 2); Y < Bottom; ++Y)
        {
            const BYTE *Luma = Bytes + Pitch * Y;
            const BYTE *Uv = Chroma + Pitch * (Y / 2);
            ULONG *Line = State.Pixels + State.Width * Y;
            for (ULONG X = Coordinate(Rect); X < Right; ++X)
            {
                // RDP uses full range BT.709.
                LONG Intensity = Luma[X] << 14;
                LONG U = Uv[X & ~1UL] - 128;
                LONG V = Uv[X | 1] - 128;
                ULONG Red = Component(Intensity + 25802 * V);
                ULONG Green = Component(Intensity - 3069 * U - 7670 * V);
                ULONG Blue = Component(Intensity + 30402 * U);
                Line[X] = (Red << 16) | (Green << 8) | Blue;
            }
        }
    }
    return S_OK;
}

static HRESULT
CreateSample(
    _In_ DWORD Size,
    _In_ DWORD Alignment,
    _In_reads_bytes_opt_(Size) const BYTE *Input,
    _Out_ IMFSample **Result)
{
    *Result = NULL;
    IMFMediaBuffer *Buffer;
    HRESULT Status = MFCreateAlignedMemoryBuffer(Size, Alignment, &Buffer);
    if (FAILED(Status))
        return Status;
    if (Input)
    {
        BYTE *Bytes;
        Status = Buffer->Lock(&Bytes, NULL, NULL);
        if (SUCCEEDED(Status))
        {
            CopyMemory(Bytes, Input, Size);
            Status = Buffer->Unlock();
        }
        if (SUCCEEDED(Status))
            Status = Buffer->SetCurrentLength(Size);
    }
    IMFSample *Sample = NULL;
    if (SUCCEEDED(Status))
        Status = MFCreateSample(&Sample);
    if (SUCCEEDED(Status))
        Status = Sample->AddBuffer(Buffer);
    Buffer->Release();
    if (SUCCEEDED(Status))
        *Result = Sample;
    else if (Sample)
        Sample->Release();
    return Status;
}

HRESULT MediaDecoder::SelectOutput()
{
    for (DWORD Index = 0; Index < 64; ++Index)
    {
        IMFMediaType *Type;
        HRESULT Status = Transform->GetOutputAvailableType(0, Index, &Type);
        if (FAILED(Status))
            return Status;
        GUID Format;
        UINT64 Dimensions;
        if (SUCCEEDED(Type->GetGUID(MF_MT_SUBTYPE, &Format)) && Format == MFVideoFormat_NV12 &&
            SUCCEEDED(Type->GetUINT64(MF_MT_FRAME_SIZE, &Dimensions)))
        {
            ULONG Columns = (ULONG)(Dimensions >> 32);
            ULONG Lines = (ULONG)Dimensions;
            UINT32 Stride;
            if (FAILED(Type->GetUINT32(MF_MT_DEFAULT_STRIDE, &Stride)))
                Stride = Columns;
            if (Columns == Width && Lines == Height && Stride >= Columns &&
                Stride <= 32768 && !(Stride & 1))
            {
                Status = Transform->SetOutputType(0, Type, 0);
                Type->Release();
                if (SUCCEEDED(Status))
                {
                    Pitch = Stride;
                    Rows = Lines;
                }
                return Status;
            }
        }
        Type->Release();
    }
    return MF_E_INVALIDMEDIATYPE;
}

HRESULT
MediaDecoder::Open(
    _In_ ULONG SurfaceWidth,
    _In_ ULONG SurfaceHeight)
{
    if (!SurfaceWidth || !SurfaceHeight || SurfaceWidth > 8192 || SurfaceHeight > 8192)
        return E_INVALIDARG;
    if (Transform)
    {
        Reset();
        Transform->Release();
        Transform = NULL;
    }
    Width = (SurfaceWidth + 15) & ~15UL;
    Height = (SurfaceHeight + 15) & ~15UL;
    HRESULT Status;
    if (!Apartment)
    {
        Status = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        if (FAILED(Status))
        {
            OutputDebugStringW(L"mstscax: AVC420 COM initialization failed\n");
            return Status;
        }
        Apartment = true;
    }
    if (!Started)
    {
        Status = MFStartup(0x00020070, MFSTARTUP_LITE);
        if (FAILED(Status))
        {
            OutputDebugStringW(L"mstscax: MFStartup failed\n");
            return Status;
        }
        Started = true;
    }
    Status = CoCreateInstance(CLSID_MSH264DecoderMFT, NULL, CLSCTX_INPROC_SERVER,
                              IID_IMFTransform, (void **)&Transform);
    if (FAILED(Status))
    {
        OutputDebugStringW(L"mstscax: H.264 transform activation failed\n");
        return Status;
    }

    RequestedSoftware = false;
    IMFAttributes *Attributes;
    if (SUCCEEDED(Transform->GetAttributes(&Attributes)))
    {
        if (PreferSoftware)
            RequestedSoftware = SUCCEEDED(Attributes->SetUINT32(AccelerationH264, 0));
        Attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
        Attributes->Release();
    }

    IMFMediaType *Type;
    Status = MFCreateMediaType(&Type);
    if (SUCCEEDED(Status))
    {
        Status = Type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (SUCCEEDED(Status))
            Status = Type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        if (SUCCEEDED(Status))
            Status = Type->SetUINT64(MF_MT_FRAME_SIZE, ((UINT64)Width << 32) | Height);
        if (SUCCEEDED(Status))
            Status = Type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (SUCCEEDED(Status))
            Status = Type->SetUINT64(MF_MT_FRAME_RATE, (60ULL << 32) | 1);
        if (SUCCEEDED(Status))
            Status = Transform->SetInputType(0, Type, 0);
        Type->Release();
    }
    if (SUCCEEDED(Status))
        Status = SelectOutput();
    if (SUCCEEDED(Status))
        Status = Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (SUCCEEDED(Status))
        Status = Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    if (FAILED(Status))
    {
        Transform->Release();
        Transform = NULL;
        OutputDebugStringW(L"mstscax: AVC420 unavailable\n");
    }
    else
    {
        OutputDebugStringW(RequestedSoftware ? L"mstscax: AVC420 software decoding requested\n" :
                                                L"mstscax: AVC420 decoder default settings\n");
    }
    return Status;
}

void MediaDecoder::Reset()
{
    if (Transform)
        Transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    for (ULONG Index = 0; Index < Pending; ++Index)
        HeapFree(GetProcessHeap(), 0, Masks[Index].Regions);
    Pending = 0;
    Clock = 0;
    Rendered = false;
}

MediaDecoder::~MediaDecoder()
{
    Reset();
    if (Transform)
    {
        Transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        Transform->Release();
    }
    if (Started)
        MFShutdown();
    if (Apartment)
        CoUninitialize();
}

HRESULT
MediaDecoder::CopySample(
    _Inout_ Connection &State,
    _In_ IMFSample *Sample)
{
    if (!Pending)
        return E_UNEXPECTED;
    ULONG Match = 0;
    LONGLONG Time;
    if (SUCCEEDED(Sample->GetSampleTime(&Time)))
    {
        while (Match < Pending && Masks[Match].Time != Time)
            ++Match;
        if (Match == Pending)
            return MF_E_INVALID_TIMESTAMP;
    }

    IMFMediaBuffer *Buffer;
    HRESULT Status = Sample->ConvertToContiguousBuffer(&Buffer);
    if (FAILED(Status))
        return Status;
    BYTE *Data;
    DWORD Size;
    Status = Buffer->Lock(&Data, NULL, &Size);
    if (SUCCEEDED(Status))
    {
        Status = CopyNv12(State, Masks[Match], Data, Size, Pitch, Rows);
        Buffer->Unlock();
    }
    Buffer->Release();
    HeapFree(GetProcessHeap(), 0, Masks[Match].Regions);
    Pending -= 1;
    for (ULONG Index = Match; Index < Pending; ++Index)
        Masks[Index] = Masks[Index + 1];
    return Status;
}

HRESULT
MediaDecoder::Output(
    _Inout_ Connection &State)
{
    bool Produced = false;
    for (ULONG Index = 0; Index < ARRAYSIZE(Masks) + 4; ++Index)
    {
        MFT_OUTPUT_STREAM_INFO Info;
        HRESULT Status = Transform->GetOutputStreamInfo(0, &Info);
        if (FAILED(Status))
            return Status;
        MFT_OUTPUT_DATA_BUFFER Result = {};
        if (!(Info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES))
        {
            ULONG Size = max(Info.cbSize, Pitch * Rows * 3 / 2);
            if (Size > 256 * 1024 * 1024)
                return MF_E_INVALIDMEDIATYPE;
            Status = CreateSample(Size, Info.cbAlignment, NULL, &Result.pSample);
            if (FAILED(Status))
                return Status;
        }
        DWORD Flags = 0;
        Status = Transform->ProcessOutput(0, 1, &Result, &Flags);
        if (Result.pEvents)
            Result.pEvents->Release();
        if (Status == S_OK && Result.pSample)
        {
            Status = CopySample(State, Result.pSample);
            Produced = true;
        }
        if (Result.pSample)
            Result.pSample->Release();
        if (Status == MF_E_TRANSFORM_NEED_MORE_INPUT)
            return Produced ? S_OK : S_FALSE;
        if (Status == MF_E_TRANSFORM_STREAM_CHANGE)
            Status = SelectOutput();
        if (FAILED(Status))
            return Status;
        if (!Pending)
            return Produced ? S_OK : S_FALSE;
    }
    return E_UNEXPECTED;
}

HRESULT
MediaDecoder::Decode(
    _Inout_ Connection &State,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size)
{
    if (!Transform || Size < 8 || Pending == ARRAYSIZE(Masks))
        return E_UNEXPECTED;
    ULONG Count = Coordinate(Data) | ((ULONG)Coordinate(Data + 2) << 16);
    if (!Count || Count > (Size - 8) / 10 || Count > 65536)
        return E_INVALIDARG;
    ULONG Offset = 4 + Count * 10;
    const BYTE *Nal = Data + Offset;
    if (Nal[0] || Nal[1] || (Nal[2] != 1 && (Nal[2] || Nal[3] != 1)))
        return E_INVALIDARG;
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        if (!RegionValid(State, Data + 4 + Index * 8))
            return E_INVALIDARG;
    }

    FrameMask &Mask = Masks[Pending];
    Mask.Regions = (BYTE *)HeapAlloc(GetProcessHeap(), 0, Count * 8);
    if (!Mask.Regions)
        return E_OUTOFMEMORY;
    CopyMemory(Mask.Regions, Data + 4, Count * 8);
    Mask.Count = Count;
    Mask.Time = Clock;
    IMFSample *Sample = NULL;
    HRESULT Status = CreateSample(Size - Offset, 0, Nal, &Sample);
    if (SUCCEEDED(Status))
        Status = Sample->SetSampleTime(Clock);
    if (SUCCEEDED(Status))
        Status = Sample->SetSampleDuration(166667);
    if (SUCCEEDED(Status) && !Clock)
        Status = Sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
    if (SUCCEEDED(Status))
        Status = Transform->ProcessInput(0, Sample, 0);
    if (Sample)
        Sample->Release();
    if (FAILED(Status))
    {
        HeapFree(GetProcessHeap(), 0, Mask.Regions);
        return Status;
    }
    ++Pending;
    Clock += 166667;
    Status = Output(State);
    if (Status == S_OK && !Rendered)
    {
        OutputDebugStringW(L"mstscax: first AVC420 frame decoded\n");
        Rendered = true;
    }
    return Status;
}
}
