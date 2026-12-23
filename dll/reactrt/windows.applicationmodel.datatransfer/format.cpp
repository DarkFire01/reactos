/*
 * PROJECT:     ReactOS Windows.ApplicationModel.DataTransfer
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Format names, clipboard formats and storage medium conversions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatransfer.hpp"

#include <initguid.h>
#include <wincodec.h>
#include <shlobj.h>
#include <shellapi.h>

/* shcore exports these with C names; its header does not mark them so */
#define DT_BSOS_DEFAULT 0

extern "C"
HRESULT
WINAPI
CreateRandomAccessStreamOverStream(
    _In_ IStream *Stream,
    _In_ DWORD Options,
    _In_ REFIID Iid,
    _Outptr_ void **RandomAccessStream);

extern "C"
HRESULT
WINAPI
CreateStreamOverRandomAccessStream(
    _In_ IUnknown *RandomAccessStream,
    _In_ REFIID Iid,
    _Outptr_ void **Stream);

CLIPFORMAT DtClipShellIdList;
CLIPFORMAT DtClipFileContents;
CLIPFORMAT DtClipFileGroupW;
CLIPFORMAT DtClipPasteSucceeded;
CLIPFORMAT DtClipPreferredEffect;

namespace
{
    INIT_ONCE DtFormatsOnce = INIT_ONCE_STATIC_INIT;

    /* Names of the predefined clipboard formats, indexed by format number */
    const PCWSTR DtStandardNames[] = {
        nullptr,
        L"AnsiText",
        L"Bitmap",
        L"MetaFilePict",
        L"SymbolicLink",
        L"DataInterchangeFormat",
        L"TaggedImageFileFormat",
        L"OEMText",
        L"DeviceIndependentBitmap",
        L"Palette",
        L"PenData",
        L"RiffAudio",
        L"WaveAudio",
        L"Text",
        L"EnhancedMetafile",
        L"FileDrop",
        L"Locale",
        L"DeviceIndependentBitmapV5",
    };

    struct DtPrivateName
    {
        CLIPFORMAT Format;
        PCWSTR Name;
    };

    const DtPrivateName DtPrivateNames[] = {
        { CF_OWNERDISPLAY, L"OwnerDisplay" },
        { CF_DSPTEXT, L"DspText" },
        { CF_DSPBITMAP, L"DspBitmap" },
        { CF_DSPMETAFILEPICT, L"DspMetaFilePict" },
        { CF_DSPENHMETAFILE, L"DspEnhancedMetafile" },
    };

    struct DtKindName
    {
        PCWSTR Name;
        DtKind Kind;
    };

    /* Formats the runtime knows how to hold; every other name keeps a stream or an object */
    const DtKindName DtKnownKinds[] = {
        { L"Text", DtKind::UnicodeText },
        { L"UniformResourceLocatorW", DtKind::Uri },
        { L"HTML Format", DtKind::Html },
        { L"Shell IDList Array", DtKind::StorageItems },
        { L"Bitmap", DtKind::Bitmap },
        { L"Rich Text Format", DtKind::Utf8Text },
        { L"AnsiText", DtKind::Utf8Text },
        { L"OEMText", DtKind::Utf8Text },
        { L"UniformResourceLocator", DtKind::Utf8Text },
        { L"Csv", DtKind::Utf8Text },
        { L"UserActivityJsonArray", DtKind::Utf8Text },
        { L"EnhancedMetafile", DtKind::EnhMetafile },
        { L"DeviceIndependentBitmap", DtKind::Memory },
        { L"DeviceIndependentBitmapV5", DtKind::Memory },
        { L"Preferred DropEffect", DtKind::Memory },
        { L"Performed DropEffect", DtKind::Memory },
        { L"Logical Performed DropEffect", DtKind::Memory },
        { L"Paste Succeeded", DtKind::Memory },
        { L"DropDescription", DtKind::Memory },
        { L"CanUploadToCloudClipboard", DtKind::Memory },
        { L"CanIncludeInClipboardHistory", DtKind::Memory },
        { L"CloudClipboardDataFormats", DtKind::Memory },
        { L"ClipboardHistoryDataFormats", DtKind::Memory },
        { L"IsFromRoamingClipboard", DtKind::Memory },
        { L"MetaFilePict", DtKind::Unsupported },
    };

    /* Generic interface ids of the collections a Stream format takes as they are */
    const GUID DtCollectionIids[] = {
        { 0xbb8b8418, 0x65d1, 0x544b, { 0xb0, 0x83, 0x6d, 0x17, 0x2f, 0x56, 0x8c, 0x73 } },
        { 0x9ac00304, 0x83ea, 0x5688, { 0x87, 0xb6, 0xae, 0x38, 0xaa, 0xb6, 0x5d, 0x0b } },
        { 0x4669befc, 0xae5c, 0x52b1, { 0x8a, 0x97, 0x54, 0x66, 0xce, 0x61, 0xe9, 0x4e } },
        { 0xb0d63b78, 0x78ad, 0x5e31, { 0xb6, 0xd8, 0xe3, 0x2a, 0x0e, 0x16, 0xc4, 0x47 } },
        { 0xba666a00, 0x1555, 0x5df4, { 0x81, 0xa5, 0x07, 0xd2, 0x3f, 0x7f, 0xfc, 0xeb } },
        { 0xae075afa, 0x2f06, 0x5011, { 0x9f, 0xe1, 0x1a, 0xf3, 0x34, 0x10, 0xe7, 0x07 } },
    };

    BOOL
    CALLBACK
    DtRegisterFormats(
        _Inout_ PINIT_ONCE Once,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_ PVOID *Context)
    {
        UNREFERENCED_PARAMETER(Once);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        DtClipShellIdList = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"Shell IDList Array"));
        DtClipFileContents = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"FileContents"));
        DtClipFileGroupW = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"FileGroupDescriptorW"));
        DtClipPasteSucceeded = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"Paste Succeeded"));
        DtClipPreferredEffect = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"Preferred DropEffect"));
        return TRUE;
    }

    bool
    DtSameName(
        _In_ std::wstring_view Left,
        _In_ std::wstring_view Right)
    {
        return CompareStringOrdinal(Left.data(), static_cast<int>(Left.size()), Right.data(), static_cast<int>(Right.size()), TRUE) == CSTR_EQUAL;
    }

    HRESULT
    DtLastError(VOID)
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }

    HRESULT
    DtCloneGlobal(
        _In_ HGLOBAL Source,
        _Out_ HGLOBAL *Copy)
    {
        const SIZE_T Size = GlobalSize(Source);
        HGLOBAL Target;
        PVOID From;
        PVOID To;

        *Copy = nullptr;
        if (!Source)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        Target = GlobalAlloc(GMEM_MOVEABLE, Size ? Size : 1);
        if (!Target)
            return E_OUTOFMEMORY;
        From = GlobalLock(Source);
        To = GlobalLock(Target);
        if (!From || !To)
        {
            if (From)
                GlobalUnlock(Source);
            if (To)
                GlobalUnlock(Target);
            GlobalFree(Target);
            return DtLastError();
        }
        CopyMemory(To, From, Size);
        GlobalUnlock(Target);
        GlobalUnlock(Source);
        *Copy = Target;
        return S_OK;
    }

    HRESULT
    DtGlobalFromBytes(
        _In_reads_bytes_(Size) const void *Data,
        _In_ SIZE_T Size,
        _Out_ HGLOBAL *Memory)
    {
        HGLOBAL Target = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, Size ? Size : 1);
        PVOID To;

        *Memory = nullptr;
        if (!Target)
            return E_OUTOFMEMORY;
        To = GlobalLock(Target);
        if (!To)
        {
            GlobalFree(Target);
            return DtLastError();
        }
        if (Size)
            CopyMemory(To, Data, Size);
        GlobalUnlock(Target);
        *Memory = Target;
        return S_OK;
    }

    /* Reads a whole COM stream from its current position into movable memory */
    HRESULT
    DtGlobalFromStream(
        _In_ IStream *Stream,
        _Out_ HGLOBAL *Memory)
    {
        std::vector<BYTE> Data;
        BYTE Chunk[4096];
        ULONG Read = 0;
        HRESULT Status;

        *Memory = nullptr;
        try
        {
            for (;;)
            {
                Status = Stream->Read(Chunk, sizeof(Chunk), &Read);
                if (FAILED(Status))
                    return Status;
                Data.insert(Data.end(), Chunk, Chunk + Read);
                if (Status == S_FALSE || Read == 0)
                    break;
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return DtGlobalFromBytes(Data.data(), Data.size(), Memory);
    }

    HRESULT
    DtRandomAccessFromGlobal(
        _In_ HGLOBAL Source,
        _COM_Outptr_ wss::IRandomAccessStream **Stream)
    {
        rt::ComPtr<IStream> Memory;
        HGLOBAL Copy;
        HRESULT Status;

        *Stream = nullptr;
        Status = DtCloneGlobal(Source, &Copy);
        if (FAILED(Status))
            return Status;
        Status = CreateStreamOnHGlobal(Copy, TRUE, Memory.Put());
        if (FAILED(Status))
        {
            GlobalFree(Copy);
            return Status;
        }
        return CreateRandomAccessStreamOverStream(Memory.Get(), DT_BSOS_DEFAULT, __uuidof(wss::IRandomAccessStream), reinterpret_cast<void **>(Stream));
    }

    HRESULT
    DtHStringFromUtf16Global(
        _In_ HGLOBAL Memory,
        _Outptr_result_maybenull_ HSTRING *Text)
    {
        const SIZE_T Count = GlobalSize(Memory) / sizeof(WCHAR);
        PCWSTR Buffer;
        SIZE_T Length = 0;
        HRESULT Status;

        *Text = nullptr;
        Buffer = static_cast<PCWSTR>(GlobalLock(Memory));
        if (!Buffer)
            return DtLastError();
        while (Length < Count && Buffer[Length])
            Length++;
        Status = Length > 0xFFFFFFFF ? HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW)
                                    : WindowsCreateString(Buffer, static_cast<UINT32>(Length), Text);
        GlobalUnlock(Memory);
        return Status;
    }

    HRESULT
    DtHStringFromUtf8Global(
        _In_ HGLOBAL Memory,
        _Outptr_result_maybenull_ HSTRING *Text)
    {
        const SIZE_T Size = GlobalSize(Memory);
        const char *Buffer;
        HRESULT Status;

        *Text = nullptr;
        Buffer = static_cast<const char *>(GlobalLock(Memory));
        if (!Buffer)
            return DtLastError();
        Status = DtUtf16FromUtf8(Buffer, Size, Text);
        GlobalUnlock(Memory);
        return Status;
    }

    bool
    DtIsUtf8(
        _In_ DtKind Kind)
    {
        return Kind == DtKind::Utf8Text || Kind == DtKind::Html;
    }

    bool
    DtIsText(
        _In_ DtKind Kind)
    {
        return Kind == DtKind::UnicodeText || Kind == DtKind::Utf8Text || Kind == DtKind::Html || Kind == DtKind::Uri;
    }

    HRESULT
    DtStoreStream(
        _Inout_ DtEntry &Entry,
        _In_ IInspectable *Value)
    {
        rt::ComPtr<IStream> Stream;
        HGLOBAL Memory;
        HRESULT Status;

        Status = CreateStreamOverRandomAccessStream(Value, IID_IStream, Stream.PutVoid());
        if (Status == E_NOINTERFACE)
            return DtOriginate(TYPE_E_TYPEMISMATCH, IDS_DT_TYPE_MISMATCH);
        if (FAILED(Status))
            return Status;
        Status = DtGlobalFromStream(Stream.Get(), &Memory);
        if (FAILED(Status))
            return Status;
        Entry.Clear();
        Entry.Memory = Memory;
        return S_OK;
    }

    HRESULT
    DtImagingFactory(
        _COM_Outptr_ IWICImagingFactory **Factory)
    {
        return CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, reinterpret_cast<void **>(Factory));
    }

    /* Encodes a bitmap source as a 32 bpp BMP file in a memory stream positioned at its start */
    HRESULT
    DtEncodeBmp(
        _In_ IWICImagingFactory *Factory,
        _In_ IWICBitmapSource *Source,
        _COM_Outptr_ IStream **Stream)
    {
        rt::ComPtr<IStream> Memory;
        rt::ComPtr<IWICBitmapEncoder> Encoder;
        rt::ComPtr<IWICBitmapFrameEncode> Frame;
        rt::ComPtr<IWICFormatConverter> Converter;
        WICPixelFormatGUID Format = GUID_WICPixelFormat32bppBGRA;
        LARGE_INTEGER Start = {};
        UINT Width = 0;
        UINT Height = 0;
        HRESULT Status;

        *Stream = nullptr;
        Status = CreateStreamOnHGlobal(nullptr, TRUE, Memory.Put());
        if (SUCCEEDED(Status))
            Status = Factory->CreateFormatConverter(Converter.Put());
        if (SUCCEEDED(Status))
            Status = Converter->Initialize(Source, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(Status))
            Status = Converter->GetSize(&Width, &Height);
        if (SUCCEEDED(Status))
            Status = Factory->CreateEncoder(GUID_ContainerFormatBmp, nullptr, Encoder.Put());
        if (SUCCEEDED(Status))
            Status = Encoder->Initialize(Memory.Get(), WICBitmapEncoderNoCache);
        if (SUCCEEDED(Status))
            Status = Encoder->CreateNewFrame(Frame.Put(), nullptr);
        if (SUCCEEDED(Status))
            Status = Frame->Initialize(nullptr);
        if (SUCCEEDED(Status))
            Status = Frame->SetSize(Width, Height);
        if (SUCCEEDED(Status))
            Status = Frame->SetPixelFormat(&Format);
        if (SUCCEEDED(Status))
            Status = Frame->WriteSource(Converter.Get(), nullptr);
        if (SUCCEEDED(Status))
            Status = Frame->Commit();
        if (SUCCEEDED(Status))
            Status = Encoder->Commit();
        if (SUCCEEDED(Status))
            Status = Memory->Seek(Start, STREAM_SEEK_SET, nullptr);
        if (SUCCEEDED(Status))
            *Stream = Memory.Detach();
        return Status;
    }

    /* Decodes image file data into a top-down 32 bpp DIB section */
    HRESULT
    DtDecodeToBitmap(
        _In_ IStream *Stream,
        _Out_ HBITMAP *Bitmap)
    {
        rt::ComPtr<IWICImagingFactory> Factory;
        rt::ComPtr<IWICBitmapDecoder> Decoder;
        rt::ComPtr<IWICBitmapFrameDecode> Frame;
        rt::ComPtr<IWICFormatConverter> Converter;
        BITMAPINFO Info = {};
        HBITMAP Section;
        PVOID Bits = nullptr;
        UINT Width = 0;
        UINT Height = 0;
        HRESULT Status;

        *Bitmap = nullptr;
        Status = DtImagingFactory(Factory.Put());
        if (SUCCEEDED(Status))
            Status = Factory->CreateDecoderFromStream(Stream, nullptr, WICDecodeMetadataCacheOnDemand, Decoder.Put());
        if (SUCCEEDED(Status))
            Status = Decoder->GetFrame(0, Frame.Put());
        if (SUCCEEDED(Status))
            Status = Factory->CreateFormatConverter(Converter.Put());
        if (SUCCEEDED(Status))
            Status = Converter->Initialize(Frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(Status))
            Status = Converter->GetSize(&Width, &Height);
        if (FAILED(Status))
            return Status;
        if (!Width || !Height || Width > 0x7FFFFFFF / 4 || Height > 0x7FFFFFFF / (Width * 4))
            return E_INVALIDARG;

        Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
        Info.bmiHeader.biWidth = static_cast<LONG>(Width);
        Info.bmiHeader.biHeight = -static_cast<LONG>(Height);
        Info.bmiHeader.biPlanes = 1;
        Info.bmiHeader.biBitCount = 32;
        Info.bmiHeader.biCompression = BI_RGB;
        Section = CreateDIBSection(nullptr, &Info, DIB_RGB_COLORS, &Bits, nullptr, 0);
        if (!Section || !Bits)
            return Section ? (DeleteObject(Section), E_FAIL) : DtLastError();
        Status = Converter->CopyPixels(nullptr, Width * 4, Width * 4 * Height, static_cast<BYTE *>(Bits));
        if (FAILED(Status))
        {
            DeleteObject(Section);
            return Status;
        }
        *Bitmap = Section;
        return S_OK;
    }

    /* Waits for an operation's result, running incoming calls meanwhile when the thread is an STA */
    template <class T, class R>
    HRESULT
    DtAwait(
        _In_ wf::IAsyncOperation<T> *Operation,
        _Out_ R *Result)
    {
        using Handler = wf::IAsyncOperationCompletedHandler<T>;
        HANDLE Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        rt::ComPtr<Handler> Callback;
        DWORD Index = 0;
        HRESULT Status;

        if (!Done)
            return DtLastError();
        Callback = rt::MakeDelegate<Handler>([Done](wf::IAsyncOperation<T> *Sender, wf::AsyncStatus State) -> HRESULT {
            UNREFERENCED_PARAMETER(Sender);
            UNREFERENCED_PARAMETER(State);
            SetEvent(Done);
            return S_OK;
        });
        Status = Callback ? Operation->put_Completed(Callback.Get()) : E_OUTOFMEMORY;
        if (SUCCEEDED(Status))
        {
            Status = CoWaitForMultipleHandles(0, INFINITE, 1, &Done, &Index);
            if (Status == RPC_E_NO_SYNC || Status == CO_E_NOTINITIALIZED)
                Status = WaitForSingleObject(Done, INFINITE) == WAIT_OBJECT_0 ? S_OK : DtLastError();
        }
        if (SUCCEEDED(Status))
            Status = Operation->GetResults(Result);
        CloseHandle(Done);
        return Status;
    }

    HRESULT
    DtStreamFromReference(
        _In_ wss::IRandomAccessStreamReference *Reference,
        _COM_Outptr_ IStream **Stream)
    {
        rt::ComPtr<wf::IAsyncOperation<wss::IRandomAccessStreamWithContentType *>> Open;
        rt::ComPtr<wss::IRandomAccessStreamWithContentType> Opened;
        HRESULT Status;

        *Stream = nullptr;
        Status = Reference->OpenReadAsync(Open.Put());
        if (SUCCEEDED(Status))
            Status = DtAwait(Open.Get(), Opened.Put());
        if (SUCCEEDED(Status) && !Opened)
            Status = E_POINTER;
        if (SUCCEEDED(Status))
            Status = CreateStreamOverRandomAccessStream(Opened.Get(), IID_IStream, reinterpret_cast<void **>(Stream));
        return Status;
    }

    /* Lists the paths of storage items, in order */
    HRESULT
    DtItemPaths(
        _In_ DtStorageItems *Items,
        _Out_ std::vector<std::wstring> &Paths)
    {
        UINT32 Count = 0;
        HRESULT Status = Items->get_Size(&Count);

        for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
        {
            rt::ComPtr<ws::IStorageItem> Item;
            rt::String Path;

            Status = Items->GetAt(Index, Item.Put());
            if (SUCCEEDED(Status))
                Status = Item->get_Path(Path.Put());
            if (SUCCEEDED(Status))
            {
                try
                {
                    Paths.emplace_back(Path.View());
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
        }
        return Status;
    }

    /* CIDA with the desktop as parent and one absolute item list per path */
    HRESULT
    DtBuildIdList(
        _In_ const std::vector<std::wstring> &Paths,
        _Out_ HGLOBAL *Memory)
    {
        std::vector<PIDLIST_ABSOLUTE> Lists;
        std::vector<BYTE> Data;
        const UINT Count = static_cast<UINT>(Paths.size());
        const SIZE_T Header = sizeof(UINT) * (Count + 2);
        HRESULT Status = S_OK;

        *Memory = nullptr;
        try
        {
            for (const std::wstring &Path : Paths)
            {
                PIDLIST_ABSOLUTE List = ILCreateFromPathW(Path.c_str());
                if (!List)
                {
                    Status = E_FAIL;
                    break;
                }
                Lists.push_back(List);
            }
            if (SUCCEEDED(Status))
            {
                std::vector<UINT> Offsets;
                SIZE_T Next = Header + sizeof(USHORT);

                Offsets.push_back(static_cast<UINT>(Header));
                for (PIDLIST_ABSOLUTE List : Lists)
                {
                    Offsets.push_back(static_cast<UINT>(Next));
                    Next += ILGetSize(List);
                }
                Data.resize(Next);
                CopyMemory(Data.data(), &Count, sizeof(Count));
                CopyMemory(Data.data() + sizeof(UINT), Offsets.data(), Offsets.size() * sizeof(UINT));
                for (UINT Index = 0; Index < Count; Index++)
                    CopyMemory(Data.data() + Offsets[Index + 1], Lists[Index], ILGetSize(Lists[Index]));
            }
        }
        catch (...)
        {
            Status = E_OUTOFMEMORY;
        }
        for (PIDLIST_ABSOLUTE List : Lists)
            ILFree(List);
        if (FAILED(Status))
            return Status;
        return DtGlobalFromBytes(Data.data(), Data.size(), Memory);
    }

    HRESULT
    DtBuildDropFiles(
        _In_ const std::vector<std::wstring> &Paths,
        _Out_ HGLOBAL *Memory)
    {
        std::vector<BYTE> Data;
        DROPFILES Header = {};

        *Memory = nullptr;
        Header.pFiles = sizeof(Header);
        Header.fWide = TRUE;
        try
        {
            Data.resize(sizeof(Header));
            CopyMemory(Data.data(), &Header, sizeof(Header));
            for (const std::wstring &Path : Paths)
            {
                const BYTE *Bytes = reinterpret_cast<const BYTE *>(Path.c_str());
                Data.insert(Data.end(), Bytes, Bytes + (Path.size() + 1) * sizeof(WCHAR));
            }
            Data.push_back(0);
            Data.push_back(0);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return DtGlobalFromBytes(Data.data(), Data.size(), Memory);
    }

    HRESULT
    DtPathsFromIdList(
        _In_ HGLOBAL Memory,
        _Out_ std::vector<std::wstring> &Paths)
    {
        const SIZE_T Size = GlobalSize(Memory);
        const BYTE *Data = static_cast<const BYTE *>(GlobalLock(Memory));
        HRESULT Status = S_OK;
        UINT Count;

        if (!Data)
            return DtLastError();
        if (Size < sizeof(UINT) * 2)
        {
            GlobalUnlock(Memory);
            return DV_E_FORMATETC;
        }
        Count = *reinterpret_cast<const UINT *>(Data);
        if (Size < sizeof(UINT) * (static_cast<SIZE_T>(Count) + 2))
        {
            GlobalUnlock(Memory);
            return DV_E_FORMATETC;
        }
        const UINT *Offsets = reinterpret_cast<const UINT *>(Data + sizeof(UINT));
        if (Offsets[0] >= Size)
            Status = DV_E_FORMATETC;
        for (UINT Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
        {
            PIDLIST_ABSOLUTE Full;
            WCHAR Path[MAX_PATH];

            if (Offsets[Index + 1] >= Size)
            {
                Status = DV_E_FORMATETC;
                break;
            }
            Full = ILCombine(reinterpret_cast<PCIDLIST_ABSOLUTE>(Data + Offsets[0]), reinterpret_cast<PCUIDLIST_RELATIVE>(Data + Offsets[Index + 1]));
            if (!Full)
            {
                Status = E_OUTOFMEMORY;
                break;
            }
            if (SHGetPathFromIDListW(Full, Path))
            {
                try
                {
                    Paths.emplace_back(Path);
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
            ILFree(Full);
        }
        GlobalUnlock(Memory);
        return Status;
    }

    HRESULT
    DtPathsFromDrop(
        _In_ HGLOBAL Memory,
        _Out_ std::vector<std::wstring> &Paths)
    {
        HDROP Drop = static_cast<HDROP>(Memory);
        const UINT Count = DragQueryFileW(Drop, 0xFFFFFFFF, nullptr, 0);

        for (UINT Index = 0; Index < Count; Index++)
        {
            const UINT Length = DragQueryFileW(Drop, Index, nullptr, 0);
            std::wstring Path;

            try
            {
                Path.resize(Length + 1);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            DragQueryFileW(Drop, Index, Path.data(), Length + 1);
            Path.resize(Length);
            try
            {
                Paths.push_back(std::move(Path));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }
        return S_OK;
    }

    /* Opens each path as a StorageFolder or a StorageFile, skipping what no longer exists */
    HRESULT
    DtItemsFromPaths(
        _In_ const std::vector<std::wstring> &Paths,
        _Out_ std::vector<rt::ComPtr<ws::IStorageItem>> &Items)
    {
        rt::ComPtr<ws::IStorageFileStatics> Files;
        rt::ComPtr<ws::IStorageFolderStatics> Folders;
        const rt::StringReference FileClass(L"Windows.Storage.StorageFile");
        const rt::StringReference FolderClass(L"Windows.Storage.StorageFolder");
        HRESULT Status;

        Status = RoGetActivationFactory(FileClass.Get(), __uuidof(ws::IStorageFileStatics), Files.PutVoid());
        if (SUCCEEDED(Status))
            Status = RoGetActivationFactory(FolderClass.Get(), __uuidof(ws::IStorageFolderStatics), Folders.PutVoid());
        for (const std::wstring &Path : Paths)
        {
            const DWORD Attributes = GetFileAttributesW(Path.c_str());
            const rt::StringReference Name(Path);
            rt::ComPtr<ws::IStorageItem> Item;

            if (FAILED(Status))
                break;
            if (Attributes == INVALID_FILE_ATTRIBUTES)
                continue;
            if (Attributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                rt::ComPtr<wf::IAsyncOperation<ws::StorageFolder *>> Open;
                rt::ComPtr<ws::IStorageFolder> Folder;

                Status = Folders->GetFolderFromPathAsync(Name.Get(), Open.Put());
                if (SUCCEEDED(Status))
                    Status = DtAwait(Open.Get(), Folder.Put());
                if (SUCCEEDED(Status))
                    Status = Folder.As(Item);
            }
            else
            {
                rt::ComPtr<wf::IAsyncOperation<ws::StorageFile *>> Open;
                rt::ComPtr<ws::IStorageFile> File;

                Status = Files->GetFileFromPathAsync(Name.Get(), Open.Put());
                if (SUCCEEDED(Status))
                    Status = DtAwait(Open.Get(), File.Put());
                if (SUCCEEDED(Status))
                    Status = File.As(Item);
            }
            if (SUCCEEDED(Status))
            {
                try
                {
                    Items.push_back(std::move(Item));
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
        }
        return Status;
    }

    HRESULT
    DtStoreItemList(
        _Inout_ DtEntry &Entry,
        _In_ std::vector<rt::ComPtr<ws::IStorageItem>> Items)
    {
        rt::ComPtr<DtStorageItems> View;
        rt::ComPtr<IAgileReference> Reference;
        HRESULT Status;

        if (Items.empty())
            return DtOriginate(E_INVALIDARG, IDS_DT_EMPTY_ITEMS);
        Status = DtCreateStorageItemView(std::move(Items), View.Put());
        if (SUCCEEDED(Status))
            Status = DtAgile(View.Get(), Reference);
        if (FAILED(Status))
            return Status;
        Entry.Clear();
        Entry.Value = std::move(Reference);
        return S_OK;
    }
}

VOID
DtInitializeFormats(VOID)
{
    InitOnceExecuteOnce(&DtFormatsOnce, DtRegisterFormats, nullptr, nullptr);
}

DtKind
DtKindForName(
    _In_ std::wstring_view Name,
    _In_ bool Text)
{
    for (const DtKindName &Known : DtKnownKinds)
    {
        if (DtSameName(Known.Name, Name))
            return Known.Kind;
    }
    return Text ? DtKind::UnicodeText : DtKind::Stream;
}

HRESULT
DtFormatIdForName(
    _In_ std::wstring_view Name,
    _Out_ CLIPFORMAT *Format)
{
    UINT Registered;

    *Format = 0;
    if (Name.empty())
        return DtLastError();
    for (SIZE_T Index = 1; Index < ARRAYSIZE(DtStandardNames); Index++)
    {
        if (DtSameName(DtStandardNames[Index], Name))
        {
            *Format = static_cast<CLIPFORMAT>(Index);
            return S_OK;
        }
    }
    for (const DtPrivateName &Private : DtPrivateNames)
    {
        if (DtSameName(Private.Name, Name))
        {
            *Format = Private.Format;
            return S_OK;
        }
    }
    try
    {
        Registered = RegisterClipboardFormatW(std::wstring(Name).c_str());
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    if (!Registered)
        return DtLastError();
    *Format = static_cast<CLIPFORMAT>(Registered);
    return S_OK;
}

HRESULT
DtNameForFormatId(
    _In_ CLIPFORMAT Format,
    _Out_ std::wstring &Name)
{
    WCHAR Buffer[256];
    int Length;

    Name.clear();
    if (!Format)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    try
    {
        if (Format < ARRAYSIZE(DtStandardNames))
        {
            Name = DtStandardNames[Format];
            return S_OK;
        }
        if (Format < 0xC000)
        {
            for (const DtPrivateName &Private : DtPrivateNames)
            {
                if (Private.Format == Format)
                {
                    Name = Private.Name;
                    return S_OK;
                }
            }
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }
        Length = GetClipboardFormatNameW(Format, Buffer, 255);
        if (Length <= 0)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        Name.assign(Buffer, Length);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

DWORD
DtMediumForKind(
    _In_ DtKind Kind)
{
    switch (Kind)
    {
        case DtKind::Bitmap:
            return TYMED_GDI;
        case DtKind::Stream:
        case DtKind::EnhMetafile:
            return TYMED_ISTREAM;
        default:
            return TYMED_HGLOBAL;
    }
}

HRESULT
DtUtf16FromUtf8(
    _In_reads_(Length) const char *Text,
    _In_ SIZE_T Length,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    SIZE_T Used = 0;
    HSTRING_BUFFER Buffer;
    PWSTR Target = nullptr;
    int Count;
    HRESULT Status;

    *Result = nullptr;
    while (Used < Length && Text[Used])
        Used++;
    if (!Used)
        return S_OK;
    if (Used > 0x7FFFFFFF)
        return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    Count = MultiByteToWideChar(CP_UTF8, 0, Text, static_cast<int>(Used), nullptr, 0);
    if (Count <= 0)
        return DtLastError();
    Status = WindowsPreallocateStringBuffer(static_cast<UINT32>(Count), &Target, &Buffer);
    if (FAILED(Status))
        return Status;
    MultiByteToWideChar(CP_UTF8, 0, Text, static_cast<int>(Used), Target, Count);
    Status = WindowsPromoteStringBuffer(Buffer, Result);
    if (FAILED(Status))
        WindowsDeleteStringBuffer(Buffer);
    return Status;
}

HRESULT
DtUtf8FromUtf16(
    _In_reads_(Length) const wchar_t *Text,
    _In_ UINT32 Length,
    _Out_ std::string &Result)
{
    int Count;

    Result.clear();
    if (!Length)
        return S_OK;
    if (Length > 0x7FFFFFFF)
        return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    Count = WideCharToMultiByte(CP_UTF8, 0, Text, static_cast<int>(Length), nullptr, 0, nullptr, nullptr);
    if (Count <= 0)
        return DtLastError();
    try
    {
        Result.resize(Count);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    WideCharToMultiByte(CP_UTF8, 0, Text, static_cast<int>(Length), Result.data(), Count, nullptr, nullptr);
    return S_OK;
}

HRESULT
DtCreateUri(
    _In_ HSTRING Text,
    _COM_Outptr_ wf::IUriRuntimeClass **Uri)
{
    rt::ComPtr<wf::IUriRuntimeClassFactory> Factory;
    const rt::StringReference Name(L"Windows.Foundation.Uri");
    HRESULT Status;

    *Uri = nullptr;
    Status = RoGetActivationFactory(Name.Get(), __uuidof(wf::IUriRuntimeClassFactory), Factory.PutVoid());
    if (FAILED(Status))
        return Status;
    Status = Factory->CreateUri(Text, Uri);
    if (FAILED(Status))
        DtOriginate(Status, IDS_DT_BAD_URI);
    return Status;
}

HRESULT
DtCreateStreamReference(
    _In_ IStream *Stream,
    _COM_Outptr_ wss::IRandomAccessStreamReference **Reference)
{
    rt::ComPtr<wss::IRandomAccessStreamReferenceStatics> Statics;
    rt::ComPtr<wss::IRandomAccessStream> Random;
    const rt::StringReference Name(L"Windows.Storage.Streams.RandomAccessStreamReference");
    HRESULT Status;

    *Reference = nullptr;
    Status = CreateRandomAccessStreamOverStream(Stream, DT_BSOS_DEFAULT, __uuidof(wss::IRandomAccessStream), Random.PutVoid());
    if (SUCCEEDED(Status))
        Status = RoGetActivationFactory(Name.Get(), __uuidof(wss::IRandomAccessStreamReferenceStatics), Statics.PutVoid());
    if (SUCCEEDED(Status))
        Status = Statics->CreateFromStream(Random.Get(), Reference);
    if (SUCCEEDED(Status) && !*Reference)
        Status = E_POINTER;
    return Status;
}

/* A Stream format takes streams, stream references, storage items, URIs, their collections and property values */
HRESULT
DtCheckValueType(
    _In_ IInspectable *Value)
{
    const IID Direct[] = {
        __uuidof(wss::IRandomAccessStream),
        __uuidof(wss::IRandomAccessStreamReference),
        __uuidof(ws::IStorageItem),
        __uuidof(wf::IUriRuntimeClass),
    };
    rt::ComPtr<wf::IPropertyValue> Property;
    HRESULT Status = E_NOINTERFACE;

    for (const IID &Iid : Direct)
    {
        rt::ComPtr<IUnknown> Probe;
        if (SUCCEEDED(Value->QueryInterface(Iid, Probe.PutVoid())))
            return S_OK;
    }
    for (const GUID &Iid : DtCollectionIids)
    {
        rt::ComPtr<IUnknown> Probe;
        if (SUCCEEDED(Value->QueryInterface(Iid, Probe.PutVoid())))
            return S_OK;
    }

    if (SUCCEEDED(Value->QueryInterface(__uuidof(wf::IPropertyValue), Property.PutVoid())))
    {
        UINT32 Count = 0;
        IInspectable **Array = nullptr;

        Status = S_OK;
        if (SUCCEEDED(Property->GetInspectableArray(&Count, &Array)) && Count)
        {
            ULONG Common = 0xFFFFFFFF;

            for (UINT32 Index = 0; Index < Count; Index++)
            {
                if (!Array[Index])
                    continue;
                ULONG Supported = 0;
                for (ULONG Kind = 0; Kind < ARRAYSIZE(Direct); Kind++)
                {
                    rt::ComPtr<IUnknown> Probe;
                    if (SUCCEEDED(Array[Index]->QueryInterface(Direct[Kind], Probe.PutVoid())))
                        Supported |= 1UL << Kind;
                }
                Common &= Supported;
                Array[Index]->Release();
            }
            CoTaskMemFree(Array);
            if (!Common)
                Status = TYPE_E_TYPEMISMATCH;
        }
    }
    if (FAILED(Status))
        return DtOriginate(TYPE_E_TYPEMISMATCH, IDS_DT_UNSUPPORTED_TYPE);
    return S_OK;
}

HRESULT
DtStoreText(
    _Inout_ DtEntry &Entry,
    _In_opt_ HSTRING Text)
{
    UINT32 Length = 0;
    PCWSTR Buffer = WindowsGetStringRawBuffer(Text, &Length);
    HGLOBAL Memory;
    HRESULT Status;

    if (!DtIsText(Entry.Kind))
        return TYPE_E_TYPEMISMATCH;

    /* Text stops at an embedded null, as the clipboard would cut it there anyway */
    if (rt::HasEmbeddedNull(Text))
    {
        UINT32 Stop = 0;
        while (Stop < Length && Buffer[Stop])
            Stop++;
        Length = Stop;
    }
    if (DtIsUtf8(Entry.Kind))
    {
        std::string Bytes;
        Status = DtUtf8FromUtf16(Buffer, Length, Bytes);
        if (SUCCEEDED(Status))
            Status = DtGlobalFromBytes(Bytes.c_str(), Bytes.size() + 1, &Memory);
    }
    else
    {
        Status = DtGlobalFromBytes(Buffer, (static_cast<SIZE_T>(Length) + 1) * sizeof(WCHAR), &Memory);
        if (SUCCEEDED(Status))
        {
            PWSTR Terminator = static_cast<PWSTR>(GlobalLock(Memory));
            if (Terminator)
            {
                Terminator[Length] = UNICODE_NULL;
                GlobalUnlock(Memory);
            }
        }
    }
    if (FAILED(Status))
        return Status;
    Entry.Provider.Reset();
    Entry.Clear();
    Entry.Memory = Memory;
    return S_OK;
}

HRESULT
DtStoreStorageItems(
    _Inout_ DtEntry &Entry,
    _In_ wfc::IIterable<ws::IStorageItem *> *Items)
{
    std::vector<rt::ComPtr<ws::IStorageItem>> List;
    rt::ComPtr<wfc::IIterator<ws::IStorageItem *>> Cursor;
    boolean Present = FALSE;
    HRESULT Status;

    if (!Items)
        return E_INVALIDARG;
    Status = Items->First(Cursor.Put());
    if (SUCCEEDED(Status))
        Status = Cursor->get_HasCurrent(&Present);
    while (SUCCEEDED(Status) && Present)
    {
        rt::ComPtr<ws::IStorageItem> Item;

        Status = Cursor->get_Current(Item.Put());
        if (SUCCEEDED(Status))
        {
            try
            {
                List.push_back(std::move(Item));
            }
            catch (...)
            {
                Status = E_OUTOFMEMORY;
            }
        }
        if (SUCCEEDED(Status))
            Status = Cursor->MoveNext(&Present);
    }
    if (FAILED(Status))
        return Status;
    return DtStoreItemList(Entry, std::move(List));
}

HRESULT
DtStoreValue(
    _Inout_ DtEntry &Entry,
    _In_ IInspectable *Value)
{
    rt::ComPtr<IAgileReference> Reference;
    HRESULT Status;

    switch (Entry.Kind)
    {
        case DtKind::Uri:
        {
            rt::ComPtr<wf::IUriRuntimeClass> Uri;
            if (SUCCEEDED(Value->QueryInterface(__uuidof(wf::IUriRuntimeClass), Uri.PutVoid())))
            {
                rt::String Raw;
                Status = Uri->get_RawUri(Raw.Put());
                return SUCCEEDED(Status) ? DtStoreText(Entry, Raw.Get()) : Status;
            }
            [[fallthrough]];
        }
        case DtKind::UnicodeText:
        case DtKind::Utf8Text:
        case DtKind::Html:
        {
            rt::ComPtr<wf::IPropertyValue> Property;
            if (SUCCEEDED(Value->QueryInterface(__uuidof(wf::IPropertyValue), Property.PutVoid())))
            {
                rt::String Text;
                Status = Property->GetString(Text.Put());
                return SUCCEEDED(Status) ? DtStoreText(Entry, Text.Get()) : Status;
            }
            return DtStoreStream(Entry, Value);
        }

        case DtKind::Memory:
            return DtStoreStream(Entry, Value);

        case DtKind::Bitmap:
        {
            rt::ComPtr<wss::IRandomAccessStreamReference> Bitmap;
            Status = Value->QueryInterface(__uuidof(wss::IRandomAccessStreamReference), Bitmap.PutVoid());
            if (Status == E_NOINTERFACE)
                return DtOriginate(TYPE_E_TYPEMISMATCH, IDS_DT_TYPE_MISMATCH);
            if (SUCCEEDED(Status))
                Status = DtAgile(Value, Reference);
            if (FAILED(Status))
                return Status;
            Entry.Clear();
            Entry.Value = std::move(Reference);
            return S_OK;
        }

        case DtKind::StorageItems:
        {
            rt::ComPtr<wfc::IIterable<ws::IStorageItem *>> Items;
            rt::ComPtr<wf::IPropertyValue> Property;

            if (SUCCEEDED(Value->QueryInterface(__uuidof(wfc::IIterable<ws::IStorageItem *>), Items.PutVoid())))
                return DtStoreStorageItems(Entry, Items.Get());
            if (SUCCEEDED(Value->QueryInterface(__uuidof(wf::IPropertyValue), Property.PutVoid())))
            {
                std::vector<rt::ComPtr<ws::IStorageItem>> List;
                UINT32 Count = 0;
                IInspectable **Array = nullptr;

                Status = Property->GetInspectableArray(&Count, &Array);
                for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
                {
                    rt::ComPtr<ws::IStorageItem> Item;
                    if (Array[Index] && SUCCEEDED(Array[Index]->QueryInterface(__uuidof(ws::IStorageItem), Item.PutVoid())))
                    {
                        try
                        {
                            List.push_back(std::move(Item));
                        }
                        catch (...)
                        {
                            Status = E_OUTOFMEMORY;
                        }
                    }
                }
                for (UINT32 Index = 0; Index < Count; Index++)
                {
                    if (Array[Index])
                        Array[Index]->Release();
                }
                CoTaskMemFree(Array);
                if (SUCCEEDED(Status))
                    return DtStoreItemList(Entry, std::move(List));
            }
            else
            {
                Status = E_NOINTERFACE;
            }
            if (Status == E_NOINTERFACE)
                Status = TYPE_E_TYPEMISMATCH;
            return DtOriginate(Status, IDS_DT_BAD_ITEMS);
        }

        case DtKind::Unsupported:
            return TYPE_E_TYPEMISMATCH;

        case DtKind::Stream:
        case DtKind::EnhMetafile:
        default:
            Status = DtCheckValueType(Value);
            if (SUCCEEDED(Status))
                Status = DtAgile(Value, Reference);
            if (FAILED(Status))
                return Status;
            Entry.Clear();
            Entry.Value = std::move(Reference);
            return S_OK;
    }
}

/* Takes a format read from another data object; the medium stays owned by the caller */
HRESULT
DtStoreMedium(
    _Inout_ DtEntry &Entry,
    _In_ CLIPFORMAT Format,
    _In_ const STGMEDIUM *Medium)
{
    HGLOBAL Memory = nullptr;
    HRESULT Status;

    switch (Entry.Kind)
    {
        case DtKind::Bitmap:
        {
            rt::ComPtr<IStream> Stream;
            rt::ComPtr<wss::IRandomAccessStreamReference> Reference;
            rt::ComPtr<IAgileReference> Agile;

            if (Medium->tymed == TYMED_HGLOBAL && (Format == CF_DIB || Format == CF_DIBV5))
            {
                /* A packed DIB becomes a BMP file by putting the file header in front */
                const SIZE_T Size = GlobalSize(Medium->hGlobal);
                const BYTE *Bits;
                BITMAPFILEHEADER Header = {};
                std::vector<BYTE> File;

                if (Size + sizeof(Header) > MAXDWORD)
                    return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
                Header.bfType = 0x4D42;
                Header.bfSize = static_cast<DWORD>(Size + sizeof(Header));
                Header.bfOffBits = sizeof(Header);
                Bits = static_cast<const BYTE *>(GlobalLock(Medium->hGlobal));
                if (!Bits)
                    return DtLastError();
                try
                {
                    File.resize(sizeof(Header) + Size);
                    CopyMemory(File.data(), &Header, sizeof(Header));
                    CopyMemory(File.data() + sizeof(Header), Bits, Size);
                    Status = S_OK;
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
                GlobalUnlock(Medium->hGlobal);
                if (SUCCEEDED(Status))
                    Status = DtGlobalFromBytes(File.data(), File.size(), &Memory);
                if (SUCCEEDED(Status))
                {
                    Status = CreateStreamOnHGlobal(Memory, TRUE, Stream.Put());
                    if (FAILED(Status))
                        GlobalFree(Memory);
                }
            }
            else if (Medium->tymed == TYMED_GDI)
            {
                rt::ComPtr<IWICImagingFactory> Factory;
                rt::ComPtr<IWICBitmap> Bitmap;

                Status = DtImagingFactory(Factory.Put());
                if (SUCCEEDED(Status))
                    Status = Factory->CreateBitmapFromHBITMAP(Medium->hBitmap, nullptr, WICBitmapUseAlpha, Bitmap.Put());
                if (SUCCEEDED(Status))
                    Status = DtEncodeBmp(Factory.Get(), Bitmap.Get(), Stream.Put());
                if (FAILED(Status))
                    return DtOriginate(Status, IDS_DT_BAD_CF_BITMAP);
            }
            else
            {
                return DV_E_TYMED;
            }
            if (SUCCEEDED(Status))
                Status = DtCreateStreamReference(Stream.Get(), Reference.Put());
            if (SUCCEEDED(Status))
                Status = DtAgile(Reference.Get(), Agile);
            if (FAILED(Status))
                return Status;
            Entry.Clear();
            Entry.Value = std::move(Agile);
            return S_OK;
        }

        /* A metafile comes as its bits in a stream, kept like any stream value */
        case DtKind::EnhMetafile:
        {
            rt::ComPtr<IStream> Bits;
            rt::ComPtr<wss::IRandomAccessStream> Random;
            rt::ComPtr<IAgileReference> Agile;
            std::vector<BYTE> Data;
            UINT Size;

            if (Medium->tymed != TYMED_ENHMF)
                return DV_E_TYMED;
            Size = GetEnhMetaFileBits(Medium->hEnhMetaFile, 0, nullptr);
            if (!Size)
                return DtLastError();
            try
            {
                Data.resize(Size);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (GetEnhMetaFileBits(Medium->hEnhMetaFile, Size, Data.data()) != Size)
                return DtLastError();
            Status = DtGlobalFromBytes(Data.data(), Data.size(), &Memory);
            if (SUCCEEDED(Status))
            {
                Status = CreateStreamOnHGlobal(Memory, TRUE, Bits.Put());
                if (FAILED(Status))
                    GlobalFree(Memory);
            }
            if (SUCCEEDED(Status))
                Status = CreateRandomAccessStreamOverStream(Bits.Get(), DT_BSOS_DEFAULT, __uuidof(wss::IRandomAccessStream), Random.PutVoid());
            if (SUCCEEDED(Status))
                Status = DtCheckValueType(Random.Get());
            if (SUCCEEDED(Status))
                Status = DtAgile(Random.Get(), Agile);
            if (FAILED(Status))
                return Status;
            Entry.Clear();
            Entry.Value = std::move(Agile);
            return S_OK;
        }

        case DtKind::Stream:
        {
            rt::ComPtr<wss::IRandomAccessStream> Random;
            rt::ComPtr<IAgileReference> Agile;

            if (Medium->tymed == TYMED_HGLOBAL)
                Status = DtRandomAccessFromGlobal(Medium->hGlobal, Random.Put());
            else if (Medium->tymed == TYMED_ISTREAM)
                Status = CreateRandomAccessStreamOverStream(Medium->pstm, DT_BSOS_DEFAULT, __uuidof(wss::IRandomAccessStream), Random.PutVoid());
            else
                return DV_E_TYMED;
            if (SUCCEEDED(Status))
                Status = DtAgile(Random.Get(), Agile);
            if (FAILED(Status))
                return Status;
            Entry.Clear();
            Entry.Value = std::move(Agile);
            return S_OK;
        }

        case DtKind::Unsupported:
        case DtKind::StorageItems:
            return DV_E_FORMATETC;

        default:
            if (Medium->tymed == TYMED_HGLOBAL)
                Status = DtCloneGlobal(Medium->hGlobal, &Memory);
            else if (Medium->tymed == TYMED_ISTREAM)
                Status = DtGlobalFromStream(Medium->pstm, &Memory);
            else
                return DV_E_TYMED;
            if (FAILED(Status))
                return Status;
            Entry.Clear();
            Entry.Memory = Memory;
            return S_OK;
    }
}

/* Puts an entry's data on the medium the caller asked for; Medium->tymed holds that request */
HRESULT
DtRender(
    _In_ const DtEntry &Entry,
    _In_ CLIPFORMAT Format,
    _Inout_ STGMEDIUM *Medium)
{
    HRESULT Status;

    if (Medium->tymed != DtMediumForKind(Entry.Kind))
        return DV_E_TYMED;
    Medium->pUnkForRelease = nullptr;

    switch (Entry.Kind)
    {
        case DtKind::Bitmap:
        {
            rt::ComPtr<wss::IRandomAccessStreamReference> Reference;
            rt::ComPtr<IStream> Stream;

            if (!Entry.Value)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            Status = Entry.Value->Resolve(__uuidof(wss::IRandomAccessStreamReference), Reference.PutVoid());
            if (SUCCEEDED(Status))
                Status = DtStreamFromReference(Reference.Get(), Stream.Put());
            if (SUCCEEDED(Status))
                Status = DtDecodeToBitmap(Stream.Get(), &Medium->hBitmap);
            if (FAILED(Status))
            {
                Medium->hBitmap = nullptr;
                return DtOriginate(Status, IDS_DT_BAD_HBITMAP);
            }
            return S_OK;
        }

        case DtKind::StorageItems:
        {
            rt::ComPtr<DtStorageItems> Items;
            std::vector<std::wstring> Paths;

            Medium->hGlobal = nullptr;
            if (!Entry.Value)
                return E_UNEXPECTED;
            Status = Entry.Value->Resolve(__uuidof(DtStorageItems), Items.PutVoid());
            if (SUCCEEDED(Status))
                Status = DtItemPaths(Items.Get(), Paths);
            if (FAILED(Status))
                return Status;
            if (Format == CF_HDROP)
                return DtBuildDropFiles(Paths, &Medium->hGlobal);
            return DtBuildIdList(Paths, &Medium->hGlobal);
        }

        case DtKind::Stream:
        case DtKind::EnhMetafile:
        {
            rt::ComPtr<IInspectable> Value;
            rt::ComPtr<wss::IRandomAccessStream> Random;
            rt::ComPtr<wf::IPropertyValue> Property;
            LARGE_INTEGER Start = {};

            Medium->pstm = nullptr;
            if (!Entry.Value)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            Status = Entry.Value->Resolve(__uuidof(IInspectable), Value.PutVoid());
            if (FAILED(Status))
                return Status;
            if (SUCCEEDED(Value.As(Random)))
            {
                Status = CreateStreamOverRandomAccessStream(Random.Get(), IID_IStream, reinterpret_cast<void **>(&Medium->pstm));
            }
            else if (SUCCEEDED(Value.As(Property)))
            {
                /* A string value goes out as its UTF-16 text */
                rt::String Text;
                HGLOBAL Memory;

                Status = Property->GetString(Text.Put());
                if (FAILED(Status))
                    return DV_E_TYMED;
                Status = DtGlobalFromBytes(Text.View().data(), Text.View().size() * sizeof(WCHAR), &Memory);
                if (SUCCEEDED(Status))
                {
                    Status = CreateStreamOnHGlobal(Memory, TRUE, &Medium->pstm);
                    if (FAILED(Status))
                        GlobalFree(Memory);
                }
            }
            else
            {
                return DV_E_TYMED;
            }
            if (SUCCEEDED(Status))
                Medium->pstm->Seek(Start, STREAM_SEEK_SET, nullptr);
            return Status;
        }

        case DtKind::Unsupported:
            return DV_E_TYMED;

        default:
            Medium->hGlobal = nullptr;
            return DtCloneGlobal(Entry.Memory, &Medium->hGlobal);
    }
}

HRESULT
DtReadText(
    _In_ const DtEntry &Entry,
    _Outptr_result_maybenull_ HSTRING *Text)
{
    *Text = nullptr;
    if (DtIsText(Entry.Kind))
    {
        if (Entry.Provider)
            return E_UNEXPECTED;
        if (DtIsUtf8(Entry.Kind))
            return DtHStringFromUtf8Global(Entry.Memory, Text);
        return DtHStringFromUtf16Global(Entry.Memory, Text);
    }
    if (Entry.Kind == DtKind::Stream || Entry.Kind == DtKind::EnhMetafile)
    {
        rt::ComPtr<IInspectable> Value;
        DtEntry Reader;
        HRESULT Status;

        if (Entry.Provider)
            return E_UNEXPECTED;
        if (!Entry.Value)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        Status = Entry.Value->Resolve(__uuidof(IInspectable), Value.PutVoid());
        if (FAILED(Status))
            return Status;

        /* Custom text is read the way a Text format would take the value */
        Status = Value ? S_OK : E_POINTER;
        if (SUCCEEDED(Status))
        {
            Reader.Kind = DtKind::UnicodeText;
            Status = DtStoreValue(Reader, Value.Get());
        }
        if (SUCCEEDED(Status))
            Status = DtHStringFromUtf16Global(Reader.Memory, Text);
        if (FAILED(Status))
            DtOriginate(Status, IDS_DT_NOT_TEXT);
        return Status;
    }
    return DtOriginate(TYPE_E_TYPEMISMATCH, IDS_DT_TYPE_MISMATCH);
}

HRESULT
DtReadValue(
    _In_ const DtEntry &Entry,
    _COM_Outptr_result_maybenull_ IInspectable **Value)
{
    rt::String Text;
    HRESULT Status;

    *Value = nullptr;
    switch (Entry.Kind)
    {
        case DtKind::UnicodeText:
        case DtKind::Utf8Text:
        case DtKind::Html:
        {
            rt::ComPtr<wf::IPropertyValueStatics> Statics;
            const rt::StringReference Name(L"Windows.Foundation.PropertyValue");

            Status = DtIsUtf8(Entry.Kind) ? DtHStringFromUtf8Global(Entry.Memory, Text.Put()) : DtHStringFromUtf16Global(Entry.Memory, Text.Put());
            if (SUCCEEDED(Status))
                Status = RoGetActivationFactory(Name.Get(), __uuidof(wf::IPropertyValueStatics), Statics.PutVoid());
            if (SUCCEEDED(Status))
                Status = Statics->CreateString(Text.Get(), Value);
            return Status;
        }

        case DtKind::Uri:
        {
            rt::ComPtr<wf::IUriRuntimeClass> Uri;

            Status = DtHStringFromUtf16Global(Entry.Memory, Text.Put());
            if (SUCCEEDED(Status))
                Status = DtCreateUri(Text.Get(), Uri.Put());
            if (SUCCEEDED(Status))
                *Value = Uri.Detach();
            return Status;
        }

        case DtKind::Memory:
        {
            rt::ComPtr<wss::IRandomAccessStream> Random;

            Status = DtRandomAccessFromGlobal(Entry.Memory, Random.Put());
            if (SUCCEEDED(Status))
                *Value = Random.Detach();
            return Status;
        }

        case DtKind::Unsupported:
            return DV_E_FORMATETC;

        default:
            if (!Entry.Value)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            return Entry.Value->Resolve(__uuidof(IInspectable), reinterpret_cast<void **>(Value));
    }
}

/*
 * Finds the FORMATETC another data object offers for a clipboard format. A file drop or file group
 * also stands for the item list, and a DIB for the bitmap. Streams are preferred over memory, then GDI
 * objects, metafiles and storages.
 */
HRESULT
DtFindFormatEtc(
    _In_ bool Report,
    _In_ IDataObject *Source,
    _In_ CLIPFORMAT Format,
    _Out_ FORMATETC *Found)
{
    rt::ComPtr<IEnumFORMATETC> Enum;
    FORMATETC Item = {};
    DWORD Media = 0;
    HRESULT Status;

    DtInitializeFormats();
    ZeroMemory(Found, sizeof(*Found));
    Status = Source->EnumFormatEtc(DATADIR_GET, Enum.Put());
    if (FAILED(Status))
        return Status;

    while (!Media && Enum->Next(1, &Item, nullptr) == S_OK)
    {
        if (Item.ptd)
            CoTaskMemFree(Item.ptd);
        Item.ptd = nullptr;
        if (Item.cfFormat == Format)
            Media = Item.tymed;
    }
    if (!Media)
    {
        if (FAILED(Enum->Reset()))
            return Report ? DtOriginate(DV_E_CLIPFORMAT, IDS_DT_NO_FORMAT) : DV_E_CLIPFORMAT;
        while (!Media && Enum->Next(1, &Item, nullptr) == S_OK)
        {
            CLIPFORMAT Stands = 0;

            if (Item.ptd)
                CoTaskMemFree(Item.ptd);
            Item.ptd = nullptr;
            if (Item.cfFormat == CF_HDROP || Item.cfFormat == DtClipFileContents || Item.cfFormat == DtClipFileGroupW)
                Stands = DtClipShellIdList;
            else if (Item.cfFormat == CF_DIB || Item.cfFormat == CF_DIBV5)
                Stands = CF_BITMAP;
            if (Stands && Stands == Format)
                Media = Item.tymed;
        }
        if (!Media)
            return Report ? DtOriginate(DV_E_CLIPFORMAT, IDS_DT_NO_FORMAT) : DV_E_CLIPFORMAT;
    }

    const DWORD Order[] = { TYMED_ISTREAM, TYMED_HGLOBAL, TYMED_GDI, TYMED_ENHMF, TYMED_ISTORAGE };
    for (DWORD Medium : Order)
    {
        if (Media & Medium)
        {
            *Found = Item;
            Found->tymed = Medium;
            return S_OK;
        }
    }
    return Report ? DtOriginate(DV_E_TYMED, IDS_DT_NO_MEDIUM) : DV_E_TYMED;
}

HRESULT
DtReadForeign(
    _In_ IDataObject *Source,
    _In_ std::wstring_view Name,
    _Out_ DtEntry &Entry)
{
    FORMATETC Request;
    STGMEDIUM Medium = {};
    CLIPFORMAT Format;
    HRESULT Status;

    Status = DtFormatIdForName(Name, &Format);
    if (SUCCEEDED(Status))
        Status = DtFindFormatEtc(true, Source, Format, &Request);
    if (FAILED(Status))
        return Status;
    try
    {
        Entry.Name = Name;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    Entry.Kind = DtKindForName(Name, false);
    Entry.Clear();
    Entry.Provider.Reset();

    Status = Source->GetData(&Request, &Medium);
    if (FAILED(Status))
        return Status;
    if (Entry.Kind == DtKind::StorageItems)
    {
        std::vector<std::wstring> Paths;
        std::vector<rt::ComPtr<ws::IStorageItem>> Items;

        if (Medium.tymed != TYMED_HGLOBAL)
            Status = DV_E_TYMED;
        else if (Request.cfFormat == CF_HDROP)
            Status = DtPathsFromDrop(Medium.hGlobal, Paths);
        else if (Request.cfFormat == DtClipShellIdList)
            Status = DtPathsFromIdList(Medium.hGlobal, Paths);
        else
            Status = DV_E_FORMATETC;
        if (SUCCEEDED(Status))
            Status = DtItemsFromPaths(Paths, Items);
        if (SUCCEEDED(Status))
            Status = DtStoreItemList(Entry, std::move(Items));
        else
            DtOriginate(Status, IDS_DT_BAD_ITEMS);
    }
    else
    {
        Status = DtStoreMedium(Entry, Request.cfFormat, &Medium);
    }
    ReleaseStgMedium(&Medium);
    return Status;
}

/* Every format name another data object offers, plus the names a file drop or a DIB stand for */
HRESULT
DtForeignFormatNames(
    _In_ IDataObject *Source,
    _Inout_ std::vector<std::wstring> &Names)
{
    rt::ComPtr<IEnumFORMATETC> Enum;
    FORMATETC Item = {};
    const SIZE_T Start = Names.size();
    HRESULT Status;

    DtInitializeFormats();
    Status = Source->EnumFormatEtc(DATADIR_GET, Enum.Put());
    if (FAILED(Status))
        return S_OK;

    auto Append = [&Names](CLIPFORMAT Format) -> HRESULT {
        std::wstring Name;
        HRESULT Result = DtNameForFormatId(Format, Name);
        if (FAILED(Result))
            return Result;
        for (const std::wstring &Known : Names)
        {
            if (Known == Name)
                return S_OK;
        }
        try
        {
            Names.push_back(std::move(Name));
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    };

    while (SUCCEEDED(Status) && Enum->Next(1, &Item, nullptr) == S_OK)
    {
        if (Item.ptd)
            CoTaskMemFree(Item.ptd);
        if (!(Item.tymed & (TYMED_HGLOBAL | TYMED_ISTREAM | TYMED_ISTORAGE | TYMED_GDI | TYMED_ENHMF)))
            continue;
        Status = Append(Item.cfFormat);
        if (SUCCEEDED(Status))
        {
            if (Item.cfFormat == CF_HDROP || Item.cfFormat == DtClipFileContents || Item.cfFormat == DtClipFileGroupW)
                Status = Append(DtClipShellIdList);
            else if (Item.cfFormat == CF_DIB || Item.cfFormat == CF_DIBV5)
                Status = Append(CF_BITMAP);
        }
    }

    /* One format without a name empties the whole list */
    if (FAILED(Status))
        Names.resize(Start);
    return S_OK;
}
