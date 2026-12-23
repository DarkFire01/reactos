/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.KnownFolders
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"
#include <shlobj.h>

template <>
struct __declspec(uuid("a2f87fc6-4ea5-58cf-9490-181604fbd6a2")) __declspec(novtable)
    wf::IAsyncOperationCompletedHandler<ws::KnownFoldersAccessStatus> : wf::IAsyncOperationCompletedHandler_impl<ws::KnownFoldersAccessStatus>
{
};

template <>
struct __declspec(uuid("d7f094b5-0ea2-5654-85b9-38ee5de90ffa")) __declspec(novtable)
    wf::IAsyncOperation<ws::KnownFoldersAccessStatus> : wf::IAsyncOperation_impl<ws::KnownFoldersAccessStatus>
{
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<ws::KnownFoldersAccessStatus>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.KnownFoldersAccessStatus>";
};

namespace
{
    const GUID FolderDocuments = { 0xfdd39ad0, 0x238f, 0x46af, { 0xad, 0xb4, 0x6c, 0x85, 0x48, 0x03, 0x69, 0xc7 } };
    const GUID FolderPictures = { 0x33e28130, 0x4e1e, 0x4676, { 0x83, 0x5a, 0x98, 0x39, 0x5c, 0x3b, 0xc3, 0xbb } };
    const GUID FolderMusic = { 0x4bd8d571, 0x6d19, 0x48d3, { 0xbe, 0x97, 0x42, 0x22, 0x20, 0x08, 0x0e, 0x43 } };
    const GUID FolderVideos = { 0x18989b1d, 0x99b5, 0x455b, { 0x84, 0x1c, 0xab, 0x7c, 0x74, 0xe4, 0xdd, 0xfc } };
    const GUID FolderPlaylists = { 0xde92c1c7, 0x837f, 0x4f69, { 0xa3, 0xbb, 0x86, 0xe6, 0x31, 0x20, 0x4a, 0x23 } };
    const GUID FolderDownloads = { 0x374de290, 0x123f, 0x4565, { 0x91, 0x64, 0x39, 0xc4, 0x92, 0x5e, 0x46, 0x7b } };
    const GUID FolderScreenshots = { 0xb7bede81, 0xdf94, 0x4682, { 0xa7, 0xd8, 0x57, 0xa5, 0x26, 0x20, 0xb8, 0x6f } };
    const GUID FolderCameraRoll = { 0xab5fb87b, 0x7ce2, 0x4f83, { 0x91, 0x5d, 0x55, 0x08, 0x46, 0xc9, 0x53, 0x7b } };
    const GUID FolderSavedPictures = { 0x3b193882, 0xd3ad, 0x4eab, { 0x96, 0x5a, 0x69, 0x82, 0x9d, 0x1f, 0xb5, 0x9f } };
    const GUID FolderObjects3D = { 0x31c0dd25, 0x9439, 0x4f12, { 0xbf, 0x41, 0x7f, 0xf4, 0xed, 0xa3, 0x87, 0x22 } };
    const GUID FolderAppCaptures = { 0xedc0fe71, 0x98d8, 0x4f4a, { 0xb9, 0x20, 0xc8, 0xdc, 0x13, 0x3c, 0xb1, 0x65 } };
    const GUID FolderRecordedCalls = { 0x2f8b40c2, 0x83ed, 0x48ee, { 0xb3, 0x83, 0xa1, 0xf1, 0x57, 0xec, 0x6f, 0x9a } };
    const GUID FolderAllAppMods = { 0x7ad67899, 0x66af, 0x43ba, { 0x91, 0x56, 0x6a, 0xad, 0x42, 0xe6, 0xc5, 0x96 } };
    const GUID FolderCurrentAppMods = { 0x3db40b20, 0x2a30, 0x4dbe, { 0x91, 0x7e, 0x77, 0x1d, 0xd2, 0x1d, 0xd0, 0x99 } };

    /* Windows answers HomeGroup with this error since HomeGroup was removed */
    constexpr HRESULT HomeGroupRemoved = static_cast<HRESULT>(0x80270222);

    /*
     * The file system folder behind each known folder. Libraries resolve to their default
     * location, and are created on first use as Windows does for them. A null Id has no
     * file system folder.
     */
    struct FolderEntry
    {
        const GUID *Id;
        bool Create;
    };

    const FolderEntry Folders[] = {
        { &FolderAppCaptures, false },   /* AppCaptures */
        { &FolderCameraRoll, true },     /* CameraRoll */
        { &FolderDocuments, true },      /* DocumentsLibrary */
        { nullptr, false },              /* HomeGroup */
        { nullptr, false },              /* MediaServerDevices */
        { &FolderMusic, true },          /* MusicLibrary */
        { &FolderObjects3D, false },     /* Objects3D */
        { &FolderPictures, true },       /* PicturesLibrary */
        { &FolderPlaylists, false },     /* Playlists */
        { &FolderRecordedCalls, false }, /* RecordedCalls */
        { nullptr, false },              /* RemovableDevices */
        { &FolderSavedPictures, true },  /* SavedPictures */
        { &FolderScreenshots, false },   /* Screenshots */
        { &FolderVideos, true },         /* VideosLibrary */
        { &FolderAllAppMods, false },    /* AllAppMods */
        { &FolderCurrentAppMods, false }, /* CurrentAppMods */
        { &FolderDownloads, false },     /* DownloadsFolder */
    };

    HRESULT
    OpenKnownFolder(
        _In_ ws::KnownFolderId Folder,
        _Outptr_ ws::IStorageFolder **Result) noexcept
    {
        PWSTR Path = nullptr;

        *Result = nullptr;
        const ULONG Index = static_cast<ULONG>(Folder);
        if (Index >= ARRAYSIZE(Folders))
            return E_INVALIDARG;
        if (Folder == ws::KnownFolderId_HomeGroup)
            return WsConvertFileError(HomeGroupRemoved);
        if (!Folders[Index].Id)
            return E_NOTIMPL;

        HRESULT Status = SHGetKnownFolderPath(*Folders[Index].Id, Folders[Index].Create ? KF_FLAG_CREATE : KF_FLAG_DEFAULT, nullptr, &Path);
        if (SUCCEEDED(Status))
        {
            try
            {
                Status = WsOpenStorageFolder(std::wstring(Path), Result);
            }
            catch (...)
            {
                Status = E_OUTOFMEMORY;
            }
        }
        CoTaskMemFree(Path);
        return WsConvertFileError(Status);
    }

    HRESULT
    GetKnownFolder(
        _In_ ws::KnownFolderId Folder,
        _Outptr_ ws::IStorageFolder **Result) noexcept
    {
        if (!Result)
            return E_POINTER;
        return OpenKnownFolder(Folder, Result);
    }

    class KnownFoldersStatics final : public rt::ActivationFactory<KnownFoldersStatics, ws::IKnownFoldersStatics, ws::IKnownFoldersPlaylistsStatics,
                                                                   ws::IKnownFoldersCameraRollStatics, ws::IKnownFoldersSavedPicturesStatics,
                                                                   ws::IKnownFoldersStatics2, ws::IKnownFoldersStatics3, ws::IKnownFoldersStatics4>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.KnownFolders"; }

        STDMETHODIMP
        get_MusicLibrary(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_MusicLibrary, Value);
        }

        STDMETHODIMP
        get_PicturesLibrary(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_PicturesLibrary, Value);
        }

        STDMETHODIMP
        get_VideosLibrary(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_VideosLibrary, Value);
        }

        STDMETHODIMP
        get_DocumentsLibrary(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_DocumentsLibrary, Value);
        }

        STDMETHODIMP
        get_HomeGroup(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_HomeGroup, Value);
        }

        STDMETHODIMP
        get_RemovableDevices(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_RemovableDevices, Value);
        }

        STDMETHODIMP
        get_MediaServerDevices(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_MediaServerDevices, Value);
        }

        STDMETHODIMP
        get_Playlists(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_Playlists, Value);
        }

        STDMETHODIMP
        get_CameraRoll(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_CameraRoll, Value);
        }

        STDMETHODIMP
        get_SavedPictures(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_SavedPictures, Value);
        }

        STDMETHODIMP
        get_Objects3D(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_Objects3D, Value);
        }

        STDMETHODIMP
        get_AppCaptures(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_AppCaptures, Value);
        }

        STDMETHODIMP
        get_RecordedCalls(
            ws::IStorageFolder **Value) override
        {
            return GetKnownFolder(ws::KnownFolderId_RecordedCalls, Value);
        }

        /* Only the calling user is served here */
        STDMETHODIMP
        GetFolderForUserAsync(
            ABI::Windows::System::IUser *User,
            ws::KnownFolderId Folder,
            WsFolderOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(User);
            return GetFolderAsync(Folder, Operation);
        }

        /* A caller without an app capability mapping is a desktop caller, which Windows always allows */
        STDMETHODIMP
        RequestAccessAsync(
            ws::KnownFolderId Folder,
            IInspectable **Operation) override
        {
            using Request = rt::AsyncOperation<wf::IAsyncOperation<ws::KnownFoldersAccessStatus>>;

            UNREFERENCED_PARAMETER(Folder);
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;

            rt::ComPtr<Request> Created = rt::Make<Request>();
            if (!Created)
                return E_OUTOFMEMORY;
            Created->Complete(ws::KnownFoldersAccessStatus_Allowed);
            return Created->QueryInterface(__uuidof(wf::IAsyncOperation<ws::KnownFoldersAccessStatus>), reinterpret_cast<void **>(Operation));
        }

        STDMETHODIMP
        RequestAccessForUserAsync(
            ABI::Windows::System::IUser *User,
            ws::KnownFolderId Folder,
            IInspectable **Operation) override
        {
            UNREFERENCED_PARAMETER(User);
            return RequestAccessAsync(Folder, Operation);
        }

        STDMETHODIMP
        GetFolderAsync(
            ws::KnownFolderId Folder,
            WsFolderOperation **Operation) override
        {
            return WsRunOperation<WsFolderOperation>([Folder](ws::IStorageFolder **Result) -> HRESULT {
                return OpenKnownFolder(Folder, Result);
            }, Operation);
        }
    };
}

HRESULT
WsCreateKnownFoldersFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<KnownFoldersStatics>(Factory);
}
