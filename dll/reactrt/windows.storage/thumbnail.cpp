/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Thumbnails of storage files and folders
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"
#include <shobjidl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <propvarutil.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>

/* IShellItemImageFactory, which this shobjidl.h does not declare */
struct __declspec(uuid("bcc18b79-ba16-442f-80c4-8a59c30c463b")) __declspec(novtable) IWsItemImageFactory : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetImage(SIZE Size, ULONG Flags, HBITMAP *Bitmap) = 0;
};

/* ISharedBitmap, what the thumbnail cache hands out */
struct __declspec(uuid("091162a4-bc96-411f-aae8-c5122cd03363")) __declspec(novtable) IWsSharedBitmap : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetSharedBitmap(HBITMAP *Bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSize(SIZE *Size) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFormat(ULONG *AlphaType) = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeBitmap(HBITMAP Bitmap, ULONG AlphaType) = 0;
    virtual HRESULT STDMETHODCALLTYPE Detach(HBITMAP *Bitmap) = 0;
};

struct WsThumbnailId
{
    BYTE Value[16];
};

/* IThumbnailCache */
struct __declspec(uuid("f676c15d-596a-4ce2-8234-33996f445db1")) __declspec(novtable) IWsThumbnailCache : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetThumbnail(IShellItem *Item, UINT Size, ULONG Flags, IWsSharedBitmap **Bitmap, ULONG *CacheFlags,
                                                   WsThumbnailId *Id) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetThumbnailByID(WsThumbnailId Id, UINT Size, IWsSharedBitmap **Bitmap, ULONG *CacheFlags) = 0;
};

extern "C" DECLSPEC_IMPORT HRESULT WINAPI SHGetImageList(int List, REFIID Iid, void **Object);

namespace
{
    const CLSID CLSID_WsLocalThumbnailCache = { 0x50ef4544, 0xac9f, 0x4a8e, { 0xb2, 0x1b, 0x8a, 0x26, 0x18, 0x0d, 0xb1, 0x3f } };
    const CLSID CLSID_WsImagingFactory2 = { 0x317d06e8, 0x5f24, 0x433d, { 0xbd, 0xf7, 0x79, 0xce, 0x68, 0xd8, 0xab, 0xc2 } };
    const GUID GUID_WsVendorMicrosoft = { 0xf0e749ca, 0xedef, 0x4589, { 0xa7, 0x3a, 0xee, 0x0e, 0x62, 0x6a, 0x2a, 0x2b } };
    const GUID GUID_WsVendorMicrosoftBuiltIn = { 0x257a30fd, 0x06b6, 0x462b, { 0xae, 0xa4, 0x63, 0xf7, 0x0b, 0x86, 0xe5, 0x33 } };
    const GUID GUID_WsContainerBmp = { 0x0af1d87e, 0xfcfe, 0x4188, { 0xbd, 0xeb, 0xa7, 0x90, 0x64, 0x71, 0xcb, 0xe3 } };
    const GUID GUID_WsContainerPng = { 0x1b7cfaf4, 0x713f, 0x473c, { 0xbb, 0xcd, 0x61, 0x37, 0x42, 0x5f, 0xae, 0xaf } };
    const GUID GUID_WsContainerJpeg = { 0x19e4a5aa, 0x5662, 0x4fc5, { 0xa0, 0xc0, 0x17, 0x58, 0x02, 0x8e, 0x10, 0x57 } };
    const GUID GUID_WsPixel32bppBGRA = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f } };
    const GUID GUID_WsPixel32bppPBGRA = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10 } };
    const GUID BHID_WsStream = { 0x1cebb3ab, 0x7c10, 0x499a, { 0xa4, 0x17, 0x92, 0xca, 0x16, 0xc4, 0xcb, 0x83 } };
    const GUID BHID_WsLinkTargetItem = { 0x3981e228, 0xf559, 0x11d3, { 0x8e, 0x3a, 0x00, 0xc0, 0x4f, 0x68, 0x37, 0xd5 } };
    const PROPERTYKEY PKEY_WsKind = { { 0x1e3ee840, 0xbc2b, 0x476c, { 0x82, 0x37, 0x2a, 0xcd, 0x1a, 0x83, 0x9b, 0x22 } }, 3 };

    /* Largest edge a thumbnail request may ask for */
    constexpr UINT32 MaxEdge = 1600;

    /* A desktop process has no CoreWindow, so the scale factor stays at 100 percent */
    constexpr UINT32 ScalePercent = 100;

    /* ThumbnailOptions */
    constexpr ULONG OptionCachedOnly = 0x1;
    constexpr ULONG OptionResize = 0x2;
    constexpr ULONG OptionCurrentScale = 0x4;

    /* ThumbnailMode values that pick the cropped and wide layouts */
    constexpr ULONG ModeVideos = 1;
    constexpr ULONG ModeMusic = 2;
    constexpr ULONG ModeList = 4;
    constexpr ULONG ModeSingleItem = 5;

    /* Image request flags; the low byte matches SIIGBF */
    constexpr ULONG ImageBiggerOk = 0x1;
    constexpr ULONG ImageIconOnly = 0x4;
    constexpr ULONG ImageThumbnailOnly = 0x8;
    constexpr ULONG ImageInCacheOnly = 0x10;
    constexpr ULONG ImageCropSquare = 0x20;
    constexpr ULONG ImageWide = 0x40;
    constexpr ULONG ImageScaleUp = 0x100;
    constexpr ULONG ImageSkipFast = 0x10000;
    constexpr ULONG ImageNoCache = 0x20000;
    constexpr ULONG ImageAppStyle = 0x40000;
    constexpr ULONG ImageFastOnly = 0x80000;
    constexpr ULONG ImageFullExtract = 0x100000;

    /* WTS_FLAGS and WTS_CACHEFLAGS bits */
    constexpr ULONG CacheInCacheOnly = 0x1;
    constexpr ULONG CacheFastExtract = 0x2;
    constexpr ULONG CacheDoNotCache = 0x20;
    constexpr ULONG CacheScaleToSize = 0x40;
    constexpr ULONG CacheSkipFast = 0x80;
    constexpr ULONG CacheForceExtract = 0xC00;
    constexpr ULONG CacheCropSquare = 0x200;
    constexpr ULONG CacheAppStyle = 0x2000;
    constexpr ULONG CacheWide = 0x4000;
    constexpr ULONG CacheScaleUp = 0x10000;
    constexpr ULONG CacheLowQuality = 0x1;

    /* WTS_ALPHATYPE of a shared bitmap with alpha */
    constexpr ULONG AlphaArgb = 2;

    /* WTS_E_FAILEDEXTRACTION and the errors after it that mean there is no thumbnail */
    constexpr HRESULT NoThumbnailFirst = static_cast<HRESULT>(0x8004B200);
    constexpr HRESULT NoThumbnailLast = static_cast<HRESULT>(0x8004B206);

    /* System.Kind values the thumbnail decision looks at */
    constexpr ULONG KindPicture = 0x1;
    constexpr ULONG KindMusic = 0x2;
    constexpr ULONG KindVideo = 0x4;
    constexpr ULONG KindMovie = 0x8;
    constexpr ULONG KindRecordedTv = 0x10;
    constexpr ULONG KindDocument = 0x20;
    constexpr ULONG KindFolder = 0x40;

    /* Encoded image formats a thumbnail stream comes in */
    constexpr ULONG StreamJpeg = 1;
    constexpr ULONG StreamBmp = 2;
    constexpr ULONG StreamPng = 3;

    struct FormatEntry
    {
        ULONG Type;
        const GUID *Container;
        PCWSTR ContentType;
    };

    const FormatEntry Formats[] = {
        { StreamJpeg, &GUID_WsContainerJpeg, L"image/jpeg" },
        { StreamBmp, &GUID_WsContainerBmp, L"image/bmp" },
        { StreamPng, &GUID_WsContainerPng, L"image/png" },
    };

    PCWSTR
    ContentTypeOf(
        _In_ ULONG Type) noexcept
    {
        for (const FormatEntry &Entry : Formats)
        {
            if (Entry.Type == Type)
                return Entry.ContentType;
        }
        return nullptr;
    }

    /* What one image request produced */
    struct ImageResult
    {
        rt::ComPtr<IStream> Stream;
        ULONG Type = 0;
        bool Icon = false;
        ULONG CacheFlags = 0;
        SIZE Size = {};
    };

    /* A read-only stream over bytes its clones share */
    class SharedImageStream final : public IStream
    {
    public:
        SharedImageStream(
            _In_ std::shared_ptr<const std::vector<BYTE>> Data,
            _In_ ULONGLONG Position) noexcept : m_Data(std::move(Data)), m_Position(Position)
        {
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_ISequentialStream) || IsEqualIID(Iid, IID_IStream) ||
                IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<IStream *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_References.fetch_add(1) + 1; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        Read(
            void *Buffer,
            ULONG Count,
            ULONG *Read) override
        {
            std::scoped_lock Lock(m_Lock);
            const ULONGLONG Size = m_Data->size();
            ULONG Copied = 0;

            if (m_Position < Size)
                Copied = static_cast<ULONG>(std::min<ULONGLONG>(Count, Size - m_Position));
            if (Copied)
                memcpy(Buffer, m_Data->data() + m_Position, Copied);
            m_Position += Copied;
            if (Read)
                *Read = Copied;
            return Copied == Count ? S_OK : S_FALSE;
        }

        STDMETHODIMP
        Write(
            const void *Buffer,
            ULONG Count,
            ULONG *Written) override
        {
            UNREFERENCED_PARAMETER(Buffer);
            UNREFERENCED_PARAMETER(Count);
            if (Written)
                *Written = 0;
            return STG_E_ACCESSDENIED;
        }

        STDMETHODIMP
        Seek(
            LARGE_INTEGER Move,
            DWORD Origin,
            ULARGE_INTEGER *NewPosition) override
        {
            std::scoped_lock Lock(m_Lock);
            LONGLONG Base;

            if (Origin == STREAM_SEEK_SET)
                Base = 0;
            else if (Origin == STREAM_SEEK_CUR)
                Base = static_cast<LONGLONG>(m_Position);
            else if (Origin == STREAM_SEEK_END)
                Base = static_cast<LONGLONG>(m_Data->size());
            else
                return STG_E_INVALIDFUNCTION;

            const LONGLONG Target = Base + Move.QuadPart;
            if (Target < 0)
                return STG_E_INVALIDFUNCTION;
            m_Position = static_cast<ULONGLONG>(Target);
            if (NewPosition)
                NewPosition->QuadPart = m_Position;
            return S_OK;
        }

        STDMETHODIMP
        SetSize(
            ULARGE_INTEGER Size) override
        {
            UNREFERENCED_PARAMETER(Size);
            return STG_E_ACCESSDENIED;
        }

        STDMETHODIMP
        CopyTo(
            IStream *Target,
            ULARGE_INTEGER Count,
            ULARGE_INTEGER *Read,
            ULARGE_INTEGER *Written) override
        {
            ULONGLONG Start;
            ULONGLONG Length = 0;
            {
                std::scoped_lock Lock(m_Lock);
                Start = m_Position;
                if (Start < m_Data->size())
                    Length = std::min<ULONGLONG>(Count.QuadPart, m_Data->size() - Start);
                m_Position = Start + Length;
            }

            ULONGLONG Done = 0;
            HRESULT Status = S_OK;
            while (Done < Length && SUCCEEDED(Status))
            {
                const ULONG Chunk = static_cast<ULONG>(std::min<ULONGLONG>(Length - Done, 0x100000));
                ULONG Put = 0;
                Status = Target->Write(m_Data->data() + Start + Done, Chunk, &Put);
                Done += Put;
                if (SUCCEEDED(Status) && Put != Chunk)
                    Status = STG_E_MEDIUMFULL;
            }
            if (Read)
                Read->QuadPart = Length;
            if (Written)
                Written->QuadPart = Done;
            return Status;
        }

        STDMETHODIMP
        Commit(
            DWORD Flags) override
        {
            UNREFERENCED_PARAMETER(Flags);
            return S_OK;
        }

        STDMETHODIMP Revert() override { return S_OK; }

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
            UNREFERENCED_PARAMETER(Flags);
            if (!Info)
                return STG_E_INVALIDPOINTER;
            ZeroMemory(Info, sizeof(*Info));
            Info->type = STGTY_STREAM;
            Info->cbSize.QuadPart = m_Data->size();
            Info->grfMode = STGM_READ | STGM_SHARE_DENY_NONE;
            return S_OK;
        }

        STDMETHODIMP
        Clone(
            IStream **Stream) override
        {
            if (!Stream)
                return STG_E_INVALIDPOINTER;
            std::scoped_lock Lock(m_Lock);
            *Stream = new (std::nothrow) SharedImageStream(m_Data, m_Position);
            return *Stream ? S_OK : E_OUTOFMEMORY;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        std::mutex m_Lock;
        std::shared_ptr<const std::vector<BYTE>> m_Data;
        ULONGLONG m_Position;
    };

    /* Copies an encoded image into a read-only stream, as SHCreateReadOnlySharedMemoryStream does */
    HRESULT
    MakeReadOnlyCopy(
        _In_ IStream *Source,
        _Outptr_ IStream **Copy) noexcept
    {
        STATSTG Info = {};
        LARGE_INTEGER Start = {};

        *Copy = nullptr;
        HRESULT Status = Source->Stat(&Info, STATFLAG_NONAME);
        if (FAILED(Status))
            return Status;
        if (Info.cbSize.QuadPart > MAXDWORD)
            return E_OUTOFMEMORY;

        std::shared_ptr<std::vector<BYTE>> Data;
        try
        {
            Data = std::make_shared<std::vector<BYTE>>(static_cast<size_t>(Info.cbSize.QuadPart));
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        Status = Source->Seek(Start, STREAM_SEEK_SET, nullptr);
        if (SUCCEEDED(Status) && !Data->empty())
        {
            ULONG Read = 0;
            Status = Source->Read(Data->data(), static_cast<ULONG>(Data->size()), &Read);
            if (SUCCEEDED(Status) && Read != Data->size())
                Status = E_FAIL;
        }
        if (FAILED(Status))
            return Status;

        *Copy = new (std::nothrow) SharedImageStream(std::move(Data), 0);
        return *Copy ? S_OK : E_OUTOFMEMORY;
    }

    /* StorageItemThumbnail: the image stream plus how it was made */
    class Thumbnail final : public rt::Object<Thumbnail, wss::IRandomAccessStreamWithContentType, wss::IContentTypeProvider, wss::IRandomAccessStream,
                                              wss::IOutputStream, wf::IClosable, wss::IInputStream, wsfp::IThumbnailProperties>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.FileProperties.StorageItemThumbnail"; }

        HRESULT
        Initialize(
            _In_ wss::IRandomAccessStream *Inner,
            _In_ HSTRING ContentType,
            _In_ bool FullSize,
            _In_ ULONG Type,
            _In_ UINT32 Width,
            _In_ UINT32 Height) noexcept
        {
            m_Inner = Inner;
            m_FullSize = FullSize;
            m_Type = Type;
            m_Width = Width;
            m_Height = Height;
            return m_ContentType.Duplicate(ContentType);
        }

        STDMETHODIMP
        get_Size(
            UINT64 *Value) override
        {
            return Inner()->get_Size(Value);
        }

        STDMETHODIMP
        put_Size(
            UINT64 Value) override
        {
            return Inner()->put_Size(Value);
        }

        STDMETHODIMP
        GetInputStreamAt(
            UINT64 Position,
            wss::IInputStream **Stream) override
        {
            return Inner()->GetInputStreamAt(Position, Stream);
        }

        STDMETHODIMP
        GetOutputStreamAt(
            UINT64 Position,
            wss::IOutputStream **Stream) override
        {
            return Inner()->GetOutputStreamAt(Position, Stream);
        }

        STDMETHODIMP
        get_Position(
            UINT64 *Value) override
        {
            return Inner()->get_Position(Value);
        }

        STDMETHODIMP
        Seek(
            UINT64 Position) override
        {
            return Inner()->Seek(Position);
        }

        /* A clone is another thumbnail with the same properties over a clone of the stream */
        STDMETHODIMP
        CloneStream(
            wss::IRandomAccessStream **Stream) override
        {
            rt::ComPtr<wss::IRandomAccessStream> Cloned;

            if (!Stream)
                return E_POINTER;
            *Stream = nullptr;
            HRESULT Status = Inner()->CloneStream(Cloned.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<Thumbnail> Copy = rt::Make<Thumbnail>();
            if (!Copy)
                return E_OUTOFMEMORY;
            Status = Copy->Initialize(Cloned.Get(), m_ContentType.Get(), m_FullSize, m_Type, m_Width, m_Height);
            if (FAILED(Status))
                return Status;
            *Stream = static_cast<wss::IRandomAccessStream *>(Copy.Detach());
            return S_OK;
        }

        STDMETHODIMP
        get_CanRead(
            boolean *Value) override
        {
            return Inner()->get_CanRead(Value);
        }

        STDMETHODIMP
        get_CanWrite(
            boolean *Value) override
        {
            return Inner()->get_CanWrite(Value);
        }

        STDMETHODIMP
        ReadAsync(
            wss::IBuffer *Buffer,
            UINT32 Count,
            wss::InputStreamOptions Options,
            WsReadOperation **Operation) override
        {
            rt::ComPtr<wss::IInputStream> Input;
            const HRESULT Status = Inner().As(Input);
            return FAILED(Status) ? Status : Input->ReadAsync(Buffer, Count, Options, Operation);
        }

        STDMETHODIMP
        WriteAsync(
            wss::IBuffer *Buffer,
            WsWriteOperation **Operation) override
        {
            rt::ComPtr<wss::IOutputStream> Output;
            const HRESULT Status = Inner().As(Output);
            return FAILED(Status) ? Status : Output->WriteAsync(Buffer, Operation);
        }

        STDMETHODIMP
        FlushAsync(
            IInspectable **Operation) override
        {
            rt::ComPtr<wss::IOutputStream> Output;
            const HRESULT Status = Inner().As(Output);
            return FAILED(Status) ? Status : Output->FlushAsync(Operation);
        }

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wf::IClosable> Closable;
            const HRESULT Status = Inner().As(Closable);
            return FAILED(Status) ? Status : Closable->Close();
        }

        STDMETHODIMP
        get_ContentType(
            HSTRING *Value) override
        {
            return m_ContentType.CopyTo(Value);
        }

        STDMETHODIMP
        get_OriginalWidth(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Width;
            return S_OK;
        }

        STDMETHODIMP
        get_OriginalHeight(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Height;
            return S_OK;
        }

        STDMETHODIMP
        get_ReturnedSmallerCachedSize(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_FullSize ? FALSE : TRUE;
            return S_OK;
        }

        STDMETHODIMP
        get_Type(
            wsfp::ThumbnailType *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = static_cast<wsfp::ThumbnailType>(m_Type);
            return S_OK;
        }

    private:
        rt::ComPtr<wss::IRandomAccessStream>
        Inner() noexcept
        {
            std::scoped_lock Lock(m_Lock);
            return m_Inner;
        }

        std::mutex m_Lock;
        rt::ComPtr<wss::IRandomAccessStream> m_Inner;
        rt::String m_ContentType;
        bool m_FullSize = true;
        ULONG m_Type = 0;
        UINT32 m_Width = 0;
        UINT32 m_Height = 0;
    };

    HRESULT
    CreateFactory(
        _Outptr_ IWICImagingFactory **Factory) noexcept
    {
        return CoCreateInstance(CLSID_WsImagingFactory2, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), reinterpret_cast<void **>(Factory));
    }

    /* Turns EXIF orientation into the flip and rotation that makes the image upright */
    WICBitmapTransformOptions
    TransformForOrientation(
        _In_ USHORT Orientation) noexcept
    {
        switch (Orientation)
        {
            case 2:
                return WICBitmapTransformFlipHorizontal;
            case 3:
                return WICBitmapTransformRotate180;
            case 4:
                return WICBitmapTransformFlipVertical;
            case 5:
                return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
            case 6:
                return WICBitmapTransformRotate90;
            case 7:
                return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
            case 8:
                return WICBitmapTransformRotate270;
            default:
                return WICBitmapTransformRotate0;
        }
    }

    /* Applies the orientation the frame metadata records */
    HRESULT
    OrientFrame(
        _In_ IWICImagingFactory *Factory,
        _In_ IWICBitmapFrameDecode *Frame,
        _Outptr_ IWICBitmapSource **Source) noexcept
    {
        static const PCWSTR Queries[] = { L"System.Photo.Orientation", L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}" };
        rt::ComPtr<IWICMetadataQueryReader> Reader;
        USHORT Orientation = 1;

        *Source = nullptr;
        if (SUCCEEDED(Frame->GetMetadataQueryReader(Reader.Put())))
        {
            for (PCWSTR Query : Queries)
            {
                PROPVARIANT Value;
                PropVariantInit(&Value);
                if (SUCCEEDED(Reader->GetMetadataByName(Query, &Value)))
                {
                    if (Value.vt == VT_UI2)
                        Orientation = Value.uiVal;
                    PropVariantClear(&Value);
                    break;
                }
            }
        }

        const WICBitmapTransformOptions Transform = TransformForOrientation(Orientation);
        if (Transform == WICBitmapTransformRotate0)
        {
            *Source = Frame;
            Frame->AddRef();
            return S_OK;
        }

        rt::ComPtr<IWICBitmapFlipRotator> Rotator;
        HRESULT Status = Factory->CreateBitmapFlipRotator(Rotator.Put());
        if (SUCCEEDED(Status))
            Status = Rotator->Initialize(Frame, Transform);
        if (FAILED(Status))
            return Status;
        *Source = Rotator.Detach();
        return S_OK;
    }

    /* Decodes the first frame of an image, upright; Container gets the decoder's format when asked */
    HRESULT
    DecodeImage(
        _In_ IWICImagingFactory *Factory,
        _In_ IStream *Stream,
        _In_ const GUID *Vendor,
        _Outptr_ IWICBitmapSource **Source,
        _Out_opt_ GUID *Container) noexcept
    {
        rt::ComPtr<IWICBitmapDecoder> Decoder;
        rt::ComPtr<IWICBitmapFrameDecode> Frame;

        *Source = nullptr;
        if (Container)
            *Container = GUID_NULL;
        HRESULT Status = Factory->CreateDecoderFromStream(Stream, Vendor, WICDecodeMetadataCacheOnDemand, Decoder.Put());
        if (SUCCEEDED(Status) && Container)
            Status = Decoder->GetContainerFormat(Container);
        if (SUCCEEDED(Status))
            Status = Decoder->GetFrame(0, Frame.Put());
        if (FAILED(Status))
            return Status;
        return OrientFrame(Factory, Frame.Get(), Source);
    }

    /* Encodes Source into a new memory stream, converting to Pixel or whatever the encoder settles on */
    HRESULT
    EncodeImage(
        _In_ IWICImagingFactory *Factory,
        _In_ IWICBitmapSource *Source,
        _In_ REFGUID Container,
        _In_ REFGUID Pixel,
        _Outptr_ IStream **Stream) noexcept
    {
        rt::ComPtr<IStream> Memory;
        rt::ComPtr<IWICBitmapEncoder> Encoder;
        rt::ComPtr<IWICBitmapFrameEncode> Frame;
        rt::ComPtr<IPropertyBag2> Options;
        rt::ComPtr<IWICBitmapSource> Input(Source);
        UINT Width = 0;
        UINT Height = 0;

        *Stream = nullptr;
        HRESULT Status = WsCreateMemoryStream(Memory.Put());
        if (SUCCEEDED(Status))
            Status = Factory->CreateEncoder(Container, nullptr, Encoder.Put());
        if (SUCCEEDED(Status))
            Status = Encoder->Initialize(Memory.Get(), WICBitmapEncoderNoCache);
        if (SUCCEEDED(Status))
            Status = Encoder->CreateNewFrame(Frame.Put(), Options.Put());
        if (SUCCEEDED(Status))
            Status = Frame->Initialize(Options.Get());
        if (SUCCEEDED(Status))
            Status = Source->GetSize(&Width, &Height);
        if (SUCCEEDED(Status))
            Status = Frame->SetSize(Width, Height);
        if (FAILED(Status))
            return Status;

        WICPixelFormatGUID Wanted = Pixel;
        Status = Frame->SetPixelFormat(&Wanted);
        if (FAILED(Status))
            return Status;

        WICPixelFormatGUID Have = GUID_NULL;
        Status = Source->GetPixelFormat(&Have);
        if (SUCCEEDED(Status) && !IsEqualGUID(Have, Wanted))
        {
            rt::ComPtr<IWICFormatConverter> Converter;
            Status = Factory->CreateFormatConverter(Converter.Put());
            if (SUCCEEDED(Status))
                Status = Converter->Initialize(Source, Wanted, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
            if (SUCCEEDED(Status))
                Input = Converter;
        }
        if (SUCCEEDED(Status))
            Status = Frame->WriteSource(Input.Get(), nullptr);
        if (SUCCEEDED(Status))
            Status = Frame->Commit();
        if (SUCCEEDED(Status))
            Status = Encoder->Commit();
        if (FAILED(Status))
            return Status;

        LARGE_INTEGER Start = {};
        Status = Memory->Seek(Start, STREAM_SEEK_SET, nullptr);
        if (FAILED(Status))
            return Status;
        *Stream = Memory.Detach();
        return S_OK;
    }

    /* Premultiplied 32bpp, then scaled so the image fits inside Width by Height */
    HRESULT
    ScaleToFit(
        _In_ IWICImagingFactory *Factory,
        _In_ IWICBitmapSource *Source,
        _In_ UINT Width,
        _In_ UINT Height,
        _Outptr_ IWICBitmapSource **Scaled) noexcept
    {
        rt::ComPtr<IWICFormatConverter> Converter;
        rt::ComPtr<IWICBitmapScaler> Scaler;
        UINT SourceWidth = 0;
        UINT SourceHeight = 0;

        *Scaled = nullptr;
        HRESULT Status = Factory->CreateFormatConverter(Converter.Put());
        if (SUCCEEDED(Status))
            Status = Converter->Initialize(Source, GUID_WsPixel32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(Status))
            Status = Converter->GetSize(&SourceWidth, &SourceHeight);
        if (FAILED(Status))
            return Status;
        if (!SourceWidth || !SourceHeight || !Width || !Height)
            return E_INVALIDARG;

        UINT TargetWidth = Width;
        UINT TargetHeight = Height;
        if (static_cast<ULONGLONG>(SourceWidth) * Height > static_cast<ULONGLONG>(SourceHeight) * Width)
            TargetHeight = static_cast<UINT>(std::max<ULONGLONG>(1, (static_cast<ULONGLONG>(SourceHeight) * Width + SourceWidth / 2) / SourceWidth));
        else
            TargetWidth = static_cast<UINT>(std::max<ULONGLONG>(1, (static_cast<ULONGLONG>(SourceWidth) * Height + SourceHeight / 2) / SourceHeight));

        Status = Factory->CreateBitmapScaler(Scaler.Put());
        if (SUCCEEDED(Status))
            Status = Scaler->Initialize(Converter.Get(), TargetWidth, TargetHeight, WICBitmapInterpolationModeFant);
        if (FAILED(Status))
            return Status;
        *Scaled = Scaler.Detach();
        return S_OK;
    }

    /* The centered square of an image */
    HRESULT
    CropSquare(
        _In_ IWICImagingFactory *Factory,
        _In_ IWICBitmapSource *Source,
        _Outptr_ IWICBitmapSource **Cropped) noexcept
    {
        rt::ComPtr<IWICBitmapClipper> Clipper;
        UINT Width = 0;
        UINT Height = 0;

        *Cropped = nullptr;
        HRESULT Status = Source->GetSize(&Width, &Height);
        if (FAILED(Status))
            return Status;
        if (Width == Height)
        {
            *Cropped = Source;
            Source->AddRef();
            return S_OK;
        }

        const UINT Edge = std::min(Width, Height);
        const WICRect Square = { static_cast<INT>((Width - Edge) / 2), static_cast<INT>((Height - Edge) / 2), static_cast<INT>(Edge),
                                 static_cast<INT>(Edge) };
        Status = Factory->CreateBitmapClipper(Clipper.Put());
        if (SUCCEEDED(Status))
            Status = Clipper->Initialize(Source, &Square);
        if (FAILED(Status))
            return Status;
        *Cropped = Clipper.Detach();
        return S_OK;
    }

    /* A WIC bitmap of an HBITMAP; 32bpp bitmaps whose alpha is all zero are treated as opaque */
    HRESULT
    SourceFromBitmap(
        _In_ IWICImagingFactory *Factory,
        _In_ HBITMAP Bitmap,
        _In_ bool KnownAlpha,
        _Outptr_ IWICBitmapSource **Source) noexcept
    {
        WICBitmapAlphaChannelOption Alpha = WICBitmapIgnoreAlpha;
        DIBSECTION Section = {};

        *Source = nullptr;
        if (KnownAlpha)
        {
            Alpha = WICBitmapUsePremultipliedAlpha;
        }
        else if (GetObjectW(Bitmap, sizeof(Section), &Section) == sizeof(Section) && Section.dsBm.bmBitsPixel == 32 && Section.dsBm.bmBits)
        {
            const BYTE *Row = static_cast<const BYTE *>(Section.dsBm.bmBits);
            for (LONG Y = 0; Y < Section.dsBm.bmHeight && Alpha == WICBitmapIgnoreAlpha; Y++)
            {
                for (LONG X = 0; X < Section.dsBm.bmWidth; X++)
                {
                    if (Row[X * 4 + 3])
                    {
                        Alpha = WICBitmapUsePremultipliedAlpha;
                        break;
                    }
                }
                Row += Section.dsBm.bmWidthBytes;
            }
        }

        rt::ComPtr<IWICBitmap> Created;
        const HRESULT Status = Factory->CreateBitmapFromHBITMAP(Bitmap, nullptr, Alpha, Created.Put());
        if (FAILED(Status))
            return Status;
        *Source = Created.Detach();
        return S_OK;
    }

    /* Kind flags from System.Kind */
    ULONG
    ParseKind(
        _In_ const PROPVARIANT &Value) noexcept
    {
        static const struct
        {
            PCWSTR Name;
            ULONG Flag;
        } Kinds[] = {
            { L"picture", KindPicture },   { L"music", KindMusic },       { L"video", KindVideo },   { L"movie", KindMovie },
            { L"recordedtv", KindRecordedTv }, { L"document", KindDocument }, { L"folder", KindFolder },
        };
        ULONG Flags = 0;
        ULONG Count = 0;
        PCWSTR const *Names = nullptr;
        PCWSTR Single = nullptr;

        if (Value.vt == (VT_VECTOR | VT_LPWSTR))
        {
            Count = Value.calpwstr.cElems;
            Names = Value.calpwstr.pElems;
        }
        else if (Value.vt == VT_LPWSTR && Value.pwszVal)
        {
            Single = Value.pwszVal;
            Count = 1;
            Names = &Single;
        }

        for (ULONG Index = 0; Index < Count; Index++)
        {
            if (!Names[Index])
                continue;
            for (const auto &Kind : Kinds)
            {
                if (!_wcsicmp(Names[Index], Kind.Name))
                    Flags |= Kind.Flag;
            }
        }
        return Flags;
    }

    ULONG
    GetKindFlags(
        _In_ IShellItem2 *Item) noexcept
    {
        rt::ComPtr<IPropertyStore> Store;
        PROPVARIANT Value;
        ULONG Flags = 0;

        if (FAILED(Item->GetPropertyStoreForKeys(&PKEY_WsKind, 1, GPS_FASTPROPERTIESONLY, __uuidof(IPropertyStore), Store.PutVoid())))
            return 0;
        PropVariantInit(&Value);
        if (SUCCEEDED(Store->GetValue(PKEY_WsKind, &Value)))
            Flags = ParseKind(Value);
        PropVariantClear(&Value);
        return Flags;
    }

    /* The item a link points at, or the item itself */
    HRESULT
    GetTargetItem(
        _In_ IShellItem *Item,
        _Outptr_ IShellItem2 **Target) noexcept
    {
        SFGAOF Attributes = 0;
        rt::ComPtr<IShellItem> Linked;

        *Target = nullptr;
        HRESULT Status = Item->GetAttributes(SFGAO_LINK, &Attributes);
        if (FAILED(Status))
            return Status;
        if (Attributes & SFGAO_LINK)
        {
            Status = Item->BindToHandler(nullptr, BHID_WsLinkTargetItem, __uuidof(IShellItem), Linked.PutVoid());
            if (FAILED(Status))
                return Status;
        }
        IShellItem *Source = Linked ? Linked.Get() : Item;
        return Source->QueryInterface(__uuidof(IShellItem2), reinterpret_cast<void **>(Target));
    }

    /* A folder that is not also a stream, such as a zip file */
    bool
    TreatAsFolder(
        _In_ IShellItem *Item) noexcept
    {
        SFGAOF Attributes = 0;
        if (FAILED(Item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM, &Attributes)))
            return false;
        return (Attributes & SFGAO_FOLDER) && !(Attributes & SFGAO_STREAM);
    }

    ULONG
    CacheFlagsFor(
        _In_ ULONG Flags) noexcept
    {
        ULONG Result;

        if (Flags & ImageInCacheOnly)
        {
            Result = CacheInCacheOnly;
        }
        else
        {
            if (Flags & ImageNoCache)
                Result = CacheForceExtract;
            else
                Result = SHRestricted(REST_NOTHUMBNAILCACHE) ? CacheDoNotCache : 0;
            if (Flags & ImageSkipFast)
                Result |= CacheSkipFast;
        }
        if (!(Flags & ImageBiggerOk))
            Result |= CacheScaleToSize;
        if (Flags & ImageScaleUp)
            Result |= CacheScaleUp;
        if (Flags & ImageCropSquare)
            Result |= CacheCropSquare;
        if (Flags & ImageAppStyle)
            Result |= CacheAppStyle;
        if (Flags & ImageWide)
            Result |= CacheWide;
        if (Flags & ImageFastOnly)
            Result |= CacheFastExtract;
        return Result;
    }

    /* Asks the thumbnail cache, trying once more without fast extraction when only a low quality image came back */
    HRESULT
    CachedThumbnail(
        _In_ IWICImagingFactory *Factory,
        _In_ IShellItem *Item,
        _In_ UINT32 Size,
        _In_ ULONG Flags,
        _Outptr_ IWICBitmapSource **Source,
        _Out_ ULONG *CacheFlags) noexcept
    {
        rt::ComPtr<IWsThumbnailCache> Cache;
        rt::ComPtr<IWsSharedBitmap> Shared;
        const ULONG Request = CacheFlagsFor(Flags);
        HBITMAP Bitmap = nullptr;
        ULONG Alpha = 0;

        *Source = nullptr;
        *CacheFlags = 0;
        HRESULT Status = CoCreateInstance(CLSID_WsLocalThumbnailCache, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWsThumbnailCache), Cache.PutVoid());
        if (SUCCEEDED(Status))
            Status = Cache->GetThumbnail(Item, Size, Request, Shared.Put(), CacheFlags, nullptr);
        if (FAILED(Status))
            return Status;

        if ((*CacheFlags & CacheLowQuality) && (Flags & ImageFullExtract) && !(Request & (CacheFastExtract | CacheSkipFast)))
        {
            rt::ComPtr<IWsSharedBitmap> Better;
            ULONG BetterFlags = 0;
            if (SUCCEEDED(Cache->GetThumbnail(Item, Size, Request | CacheSkipFast, Better.Put(), &BetterFlags, nullptr)))
            {
                Shared = Better;
                *CacheFlags = BetterFlags;
            }
        }

        Status = Shared->GetSharedBitmap(&Bitmap);
        if (SUCCEEDED(Status))
            Shared->GetFormat(&Alpha);
        if (FAILED(Status))
            return Status;
        return SourceFromBitmap(Factory, Bitmap, Alpha == AlphaArgb, Source);
    }

    /* Asks the item's image factory for a thumbnail or an icon */
    HRESULT
    FactoryImage(
        _In_ IWICImagingFactory *Factory,
        _In_ IShellItem *Item,
        _In_ UINT32 Size,
        _In_ ULONG Flags,
        _Outptr_ IWICBitmapSource **Source) noexcept
    {
        rt::ComPtr<IWsItemImageFactory> Images;
        const SIZE Wanted = { static_cast<LONG>(Size), static_cast<LONG>(Size) };
        HBITMAP Bitmap = nullptr;

        *Source = nullptr;
        HRESULT Status = Item->QueryInterface(__uuidof(IWsItemImageFactory), Images.PutVoid());
        if (SUCCEEDED(Status))
            Status = Images->GetImage(Wanted, Flags & 0xFF, &Bitmap);
        if (FAILED(Status))
            return Status;
        Status = SourceFromBitmap(Factory, Bitmap, false, Source);
        if (SUCCEEDED(Status))
        {
            /* Pin the pixels before the bitmap goes away */
            rt::ComPtr<IWICBitmap> Copy;
            Status = Factory->CreateBitmapFromSource(*Source, WICBitmapCacheOnLoad, Copy.Put());
            (*Source)->Release();
            *Source = SUCCEEDED(Status) ? Copy.Detach() : nullptr;
        }
        DeleteObject(Bitmap);
        return Status;
    }

    /* What the image thumbnail handler gives for a file WIC can decode */
    HRESULT
    DecodedThumbnail(
        _In_ IWICImagingFactory *Factory,
        _In_ IShellItem *Item,
        _Outptr_ IWICBitmapSource **Source) noexcept
    {
        rt::ComPtr<IStream> Content;
        rt::ComPtr<IWICBitmapSource> Decoded;
        rt::ComPtr<IWICBitmap> Copy;
        SFGAOF Attributes = 0;

        *Source = nullptr;
        if (Item->GetAttributes(SFGAO_STREAM, &Attributes) != S_OK)
            return NoThumbnailFirst;
        HRESULT Status = Item->BindToHandler(nullptr, BHID_WsStream, IID_IStream, Content.PutVoid());
        if (SUCCEEDED(Status))
            Status = DecodeImage(Factory, Content.Get(), &GUID_WsVendorMicrosoftBuiltIn, Decoded.Put(), nullptr);
        if (SUCCEEDED(Status))
            Status = Factory->CreateBitmapFromSource(Decoded.Get(), WICBitmapCacheOnLoad, Copy.Put());
        if (FAILED(Status))
            return NoThumbnailFirst;
        *Source = Copy.Detach();
        return S_OK;
    }

    /* The icon of the item from the system image list closest to Size */
    HRESULT
    ListIcon(
        _In_ IWICImagingFactory *Factory,
        _In_ IShellItem *Item,
        _In_ UINT32 Size,
        _Outptr_ IWICBitmapSource **Source) noexcept
    {
        PIDLIST_ABSOLUTE List = nullptr;
        SHFILEINFOW Info = {};
        rt::ComPtr<IImageList> Images;
        HICON Icon = nullptr;

        *Source = nullptr;
        HRESULT Status = SHGetIDListFromObject(Item, &List);
        if (FAILED(Status))
            return Status;
        const DWORD_PTR Found = SHGetFileInfoW(reinterpret_cast<PCWSTR>(List), 0, &Info, sizeof(Info), SHGFI_PIDL | SHGFI_SYSICONINDEX);
        CoTaskMemFree(List);
        if (!Found)
            return E_FAIL;

        int Wanted = SHIL_JUMBO;
        if (Size <= 16)
            Wanted = SHIL_SMALL;
        else if (Size <= 32)
            Wanted = SHIL_LARGE;
        else if (Size <= 48)
            Wanted = SHIL_EXTRALARGE;

        Status = SHGetImageList(Wanted, __uuidof(IImageList), Images.PutVoid());
        if (FAILED(Status) && Wanted == SHIL_JUMBO)
            Status = SHGetImageList(SHIL_EXTRALARGE, __uuidof(IImageList), Images.PutVoid());
        if (SUCCEEDED(Status))
            Status = Images->GetIcon(Info.iIcon, ILD_TRANSPARENT, &Icon);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IWICBitmap> Created;
        Status = Factory->CreateBitmapFromHICON(Icon, Created.Put());
        DestroyIcon(Icon);
        if (FAILED(Status))
            return Status;
        *Source = Created.Detach();
        return S_OK;
    }

    /*
     * The shell side of a thumbnail request: a thumbnail from the cache or the item, an icon when the
     * flags allow one, encoded as a bitmap stream.
     */
    HRESULT
    GetImageStream(
        _In_ IShellItem *Item,
        _In_ UINT32 Size,
        _In_ ULONG Flags,
        _Out_ ImageResult *Result) noexcept
    {
        rt::ComPtr<IWICImagingFactory> Factory;
        rt::ComPtr<IWICBitmapSource> Image;
        bool FromCache = false;

        HRESULT Status = CreateFactory(Factory.Put());
        if (FAILED(Status))
            return Status;

        Status = NoThumbnailFirst;
        if (!(Flags & ImageIconOnly))
        {
            Status = CachedThumbnail(Factory.Get(), Item, Size, Flags, Image.Put(), &Result->CacheFlags);
            FromCache = SUCCEEDED(Status);
            if (FAILED(Status) && !(Flags & (ImageFastOnly | ImageInCacheOnly)))
            {
                Status = FactoryImage(Factory.Get(), Item, Size, Flags | ImageThumbnailOnly, Image.Put());
                if (FAILED(Status))
                    Status = DecodedThumbnail(Factory.Get(), Item, Image.Put());
            }
        }
        if (FAILED(Status) && !(Flags & ImageThumbnailOnly))
        {
            Status = FactoryImage(Factory.Get(), Item, Size, (Flags & ~ImageThumbnailOnly) | ImageIconOnly, Image.Put());
            if (FAILED(Status))
                Status = ListIcon(Factory.Get(), Item, Size, Image.Put());
            Result->Icon = SUCCEEDED(Status);
        }
        if (FAILED(Status))
            return (Flags & ImageThumbnailOnly) ? NoThumbnailFirst : Status;

        /* The cache already cropped and scaled; anything else is fitted here */
        if (!FromCache)
        {
            UINT Width = 0;
            UINT Height = 0;

            if (Flags & ImageCropSquare)
            {
                rt::ComPtr<IWICBitmapSource> Square;
                Status = CropSquare(Factory.Get(), Image.Get(), Square.Put());
                if (FAILED(Status))
                    return Status;
                Image = Square;
            }
            Status = Image->GetSize(&Width, &Height);
            if (FAILED(Status))
                return Status;
            if (Size && std::max(Width, Height) > Size)
            {
                rt::ComPtr<IWICBitmapSource> Fitted;
                Status = ScaleToFit(Factory.Get(), Image.Get(), Size, Size, Fitted.Put());
                if (FAILED(Status))
                    return Status;
                Image = Fitted;
            }
        }

        UINT Width = 0;
        UINT Height = 0;
        Status = Image->GetSize(&Width, &Height);
        if (SUCCEEDED(Status))
            Status = EncodeImage(Factory.Get(), Image.Get(), GUID_WsContainerBmp, GUID_WsPixel32bppBGRA, Result->Stream.Put());
        if (FAILED(Status))
            return Status;
        Result->Type = StreamBmp;
        Result->Size.cx = static_cast<LONG>(Width);
        Result->Size.cy = static_cast<LONG>(Height);
        return S_OK;
    }

    /* The whole image as a bitmap, for scaled images past the thumbnail limit */
    HRESULT
    ResolveImageStream(
        _In_ IShellItem *Item,
        _Out_ ImageResult *Result) noexcept
    {
        rt::ComPtr<IWICImagingFactory> Factory;
        rt::ComPtr<IStream> Content;
        rt::ComPtr<IWICBitmapSource> Image;
        SFGAOF Attributes = 0;
        UINT Width = 0;
        UINT Height = 0;

        if (Item->GetAttributes(SFGAO_STREAM, &Attributes) != S_OK)
            return E_PENDING;
        HRESULT Status = CreateFactory(Factory.Put());
        if (SUCCEEDED(Status))
            Status = Item->BindToHandler(nullptr, BHID_WsStream, IID_IStream, Content.PutVoid());
        if (SUCCEEDED(Status))
            Status = DecodeImage(Factory.Get(), Content.Get(), &GUID_WsVendorMicrosoft, Image.Put(), nullptr);
        if (SUCCEEDED(Status))
            Status = Image->GetSize(&Width, &Height);
        if (SUCCEEDED(Status))
            Status = EncodeImage(Factory.Get(), Image.Get(), GUID_WsContainerBmp, GUID_WsPixel32bppBGRA, Result->Stream.Put());
        if (FAILED(Status))
            return Status;
        Result->Type = StreamBmp;
        Result->Size.cx = static_cast<LONG>(Width);
        Result->Size.cy = static_cast<LONG>(Height);
        return S_OK;
    }

    /* Rescales an encoded image to fit Size, keeping its format when it is one a thumbnail can carry */
    HRESULT
    ResizeImageStream(
        _In_ IStream *Stream,
        _In_ UINT32 Size,
        _Inout_ ImageResult *Result) noexcept
    {
        rt::ComPtr<IWICImagingFactory> Factory;
        rt::ComPtr<IWICBitmapSource> Image;
        rt::ComPtr<IWICBitmapSource> Scaled;
        rt::ComPtr<IStream> Encoded;
        LARGE_INTEGER Start = {};
        GUID Container = GUID_NULL;
        UINT Width = 0;
        UINT Height = 0;

        HRESULT Status = CreateFactory(Factory.Put());
        if (SUCCEEDED(Status))
            Status = Stream->Seek(Start, STREAM_SEEK_SET, nullptr);
        if (SUCCEEDED(Status))
            Status = DecodeImage(Factory.Get(), Stream, &GUID_WsVendorMicrosoftBuiltIn, Image.Put(), &Container);
        if (SUCCEEDED(Status))
            Status = ScaleToFit(Factory.Get(), Image.Get(), Size, Size, Scaled.Put());
        if (FAILED(Status))
            return Status;

        ULONG Type = 0;
        for (const FormatEntry &Entry : Formats)
        {
            if (IsEqualGUID(*Entry.Container, Container))
                Type = Entry.Type;
        }
        if (!Type)
        {
            Container = GUID_WsContainerJpeg;
            Type = StreamJpeg;
        }

        Status = EncodeImage(Factory.Get(), Scaled.Get(), Container, GUID_WsPixel32bppBGRA, Encoded.Put());
        if (SUCCEEDED(Status))
            Status = Scaled->GetSize(&Width, &Height);
        if (FAILED(Status))
            return Status;
        Result->Stream = Encoded;
        Result->Type = Type;
        Result->Size.cx = static_cast<LONG>(Width);
        Result->Size.cy = static_cast<LONG>(Height);
        return S_OK;
    }

    UINT32
    ScaleEdge(
        _In_ UINT32 Edge,
        _In_ bool Capped) noexcept
    {
        const UINT32 Scaled = static_cast<UINT32>(static_cast<float>(ScalePercent * Edge) / 100.0f);
        return Capped ? std::min(Scaled, MaxEdge) : Scaled;
    }

    /* Builds the thumbnail of the item at Path, or none when the shell has no thumbnail for it */
    HRESULT
    MakeThumbnail(
        _In_ const std::wstring &Path,
        _In_ ULONG Mode,
        _In_ UINT32 Size,
        _In_ ULONG Options,
        _In_ bool IsThumbnail,
        _Outptr_result_maybenull_ wss::IRandomAccessStreamWithContentType **Result)
    {
        rt::ComPtr<IShellItem> Item;
        UINT32 Edge = Size;
        const UINT32 OtherEdge = Size;

        *Result = nullptr;
        if (IsThumbnail)
            Edge = Size ? std::min(Size, MaxEdge) : 1;

        HRESULT Status = SHCreateItemFromParsingName(Path.c_str(), nullptr, __uuidof(IShellItem), Item.PutVoid());
        if (FAILED(Status))
            return Status;

        const bool IsFolder = TreatAsFolder(Item.Get());
        const bool Wide = Mode <= ModeVideos;
        const bool Crop = Mode >= ModeMusic && Mode <= ModeList;
        bool CanThumbnail = Mode == ModeSingleItem || (IsFolder && !Crop);
        bool IsMusic = false;
        bool IsPicture = false;

        if (!CanThumbnail || !IsThumbnail)
        {
            if (IsFolder)
            {
                SFGAOF Attributes = 0;
                CanThumbnail = SUCCEEDED(Item->GetAttributes(SFGAO_FILESYSTEM | SFGAO_FOLDER, &Attributes)) && !(Attributes & SFGAO_FILESYSTEM);
            }
            else
            {
                rt::ComPtr<IShellItem2> Target;
                if (SUCCEEDED(GetTargetItem(Item.Get(), Target.Put())))
                {
                    const ULONG Kind = GetKindFlags(Target.Get());
                    IsMusic = (Kind & KindMusic) != 0;
                    if ((Kind & (KindPicture | KindVideo | KindMovie | KindRecordedTv)) || (IsMusic && Crop))
                        CanThumbnail = true;
                    if (!IsThumbnail)
                        IsPicture = (Kind & KindPicture) != 0;
                }
            }
        }

        UINT32 Requested = Edge;
        if (Options & OptionCurrentScale)
            Requested = ScaleEdge(Edge, IsThumbnail || !IsPicture);

        ImageResult Image;
        Status = E_FAIL;
        if (Requested > MaxEdge)
            Status = ResolveImageStream(Item.Get(), &Image);
        if (FAILED(Status))
        {
            ULONG Flags = CanThumbnail ? ImageThumbnailOnly : ImageIconOnly;
            if (Mode == ModeSingleItem || (IsMusic && Crop && !(Options & OptionCachedOnly)))
                Flags = 0;
            Flags |= (Options & OptionCachedOnly) ? ImageFastOnly : ImageFullExtract;
            Flags |= ImageAppStyle;
            if (Edge == OtherEdge)
                Flags |= ImageBiggerOk;
            if (Crop)
                Flags |= ImageCropSquare;
            if (Wide)
                Flags |= ImageWide;

            Image = ImageResult();
            Status = GetImageStream(Item.Get(), Requested, Flags, &Image);
            if (Status >= NoThumbnailFirst && Status <= NoThumbnailLast)
                return S_OK;
            if (FAILED(Status))
                return Status;
        }

        if ((Options & OptionResize) && static_cast<UINT32>(std::max(Image.Size.cx, Image.Size.cy)) != Requested)
        {
            const rt::ComPtr<IStream> Original = Image.Stream;
            Status = ResizeImageStream(Original.Get(), Requested, &Image);
            if (FAILED(Status))
                return Status;
        }

        const PCWSTR ContentType = ContentTypeOf(Image.Type);
        if (!ContentType)
            return E_FAIL;

        rt::ComPtr<IStream> Shared;
        rt::ComPtr<wss::IRandomAccessStream> Stream;
        rt::String Type;
        Status = MakeReadOnlyCopy(Image.Stream.Get(), Shared.Put());
        if (SUCCEEDED(Status))
            Status = Type.Set(ContentType);
        if (SUCCEEDED(Status))
            Status = WsCreateRandomAccessStreamOverStream(Shared.Get(), 0, __uuidof(wss::IRandomAccessStream), Stream.PutVoid());
        if (FAILED(Status))
            return Status;

        const bool Smaller = (Image.CacheFlags & CacheLowQuality) && static_cast<UINT32>(std::min(Image.Size.cx, Image.Size.cy)) < Requested;
        rt::ComPtr<Thumbnail> Created = rt::Make<Thumbnail>();
        if (!Created)
            return E_OUTOFMEMORY;
        Status = Created->Initialize(Stream.Get(), Type.Get(), !Smaller, Image.Icon ? 1 : 0, static_cast<UINT32>(Image.Size.cx),
                                     static_cast<UINT32>(Image.Size.cy));
        if (FAILED(Status))
            return Status;
        *Result = static_cast<wss::IRandomAccessStreamWithContentType *>(Created.Detach());
        return S_OK;
    }

    HRESULT
    CheckThumbnailRequest(
        _In_ ULONG Mode,
        _In_ UINT32 Size,
        _In_ ULONG Options,
        _In_ bool IsThumbnail) noexcept
    {
        HRESULT Status = S_OK;

        if (Mode > ModeSingleItem)
            Status = WsReportError(E_INVALIDARG, L"mode");
        if (Options & ~(OptionCachedOnly | OptionResize | OptionCurrentScale))
            Status = WsReportError(E_INVALIDARG, L"options");
        if ((Options & (OptionResize | OptionCurrentScale)) == (OptionResize | OptionCurrentScale))
            Status = WsReportError(E_INVALIDARG, L"options");
        if ((Options & OptionResize) && (!Size || (IsThumbnail && Size > MaxEdge)))
            Status = WsReportError(E_INVALIDARG, L"requestedSize");
        return Status;
    }
}

UINT32
WsDefaultThumbnailSize(
    _In_ wsfp::ThumbnailMode Mode) noexcept
{
    const ULONG Value = static_cast<ULONG>(Mode);
    if (Value >= ModeMusic && Value <= ModeList)
        return 40;
    return Value == ModeSingleItem ? 256 : 190;
}

HRESULT
WsGetThumbnailAsync(
    _In_ const std::wstring &Path,
    _In_ wsfp::ThumbnailMode Mode,
    _In_ UINT32 Size,
    _In_ wsfp::ThumbnailOptions Options,
    _In_ bool IsThumbnail,
    _Outptr_ WsThumbnailOperation **Operation) noexcept
{
    const ULONG Requested = static_cast<ULONG>(Mode);
    const ULONG Flags = static_cast<ULONG>(Options);

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;

    const HRESULT Status = CheckThumbnailRequest(Requested, Size, Flags, IsThumbnail);
    if (FAILED(Status))
        return WsConvertFileError(Status);

    std::wstring Owned;
    try
    {
        Owned = Path;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return WsRunOperation<WsThumbnailOperation>([Owned = std::move(Owned), Requested, Size, Flags,
                                                 IsThumbnail](wss::IRandomAccessStreamWithContentType **Result) -> HRESULT {
        try
        {
            return MakeThumbnail(Owned, Requested, Size, Flags, IsThumbnail, Result);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }, Operation);
}
