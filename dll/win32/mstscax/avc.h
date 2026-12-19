#pragma once

#include "wire.h"

struct IMFTransform;
struct IMFSample;

namespace Rdp
{
struct FrameMask
{
    BYTE *Regions;
    ULONG Count;
    LONGLONG Time;
};

HRESULT
CopyNv12(
    _Inout_ Connection &State,
    _In_ const FrameMask &Mask,
    _In_reads_bytes_(Length) const BYTE *Bytes,
    _In_ ULONG Length,
    _In_ ULONG Pitch,
    _In_ ULONG Rows);

class MediaDecoder : public VideoDecoder
{
    IMFTransform *Transform = NULL;
    bool PreferSoftware;
    bool RequestedSoftware = false;
    bool Apartment = false;
    bool Started = false;
    bool Rendered = false;
    ULONG Width = 0;
    ULONG Height = 0;
    ULONG Pitch = 0;
    ULONG Rows = 0;
    LONGLONG Clock = 0;
    FrameMask Masks[16] = {};
    ULONG Pending = 0;

    HRESULT SelectOutput();

    HRESULT
    Output(
        _Inout_ Connection &State);

    HRESULT
    CopySample(
        _Inout_ Connection &State,
        _In_ IMFSample *Sample);

public:
    explicit
    MediaDecoder(
        _In_ bool Software = true) : PreferSoftware(Software)
    {
    }

    ~MediaDecoder();

    bool SoftwareRequested() const
    {
        return RequestedSoftware;
    }

    HRESULT
    Open(
        _In_ ULONG SurfaceWidth,
        _In_ ULONG SurfaceHeight) override;

    HRESULT
    Decode(
        _Inout_ Connection &State,
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size) override;

    void Reset() override;
};
}
