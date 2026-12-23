/*
 * PROJECT:     ReactOS Windows.Graphics.Capture
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of GraphicsCapture.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_NO_STATUS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winuser.h>
#include <objbase.h>
#include <roapi.h>
#include <winstring.h>

#define NTOS_MODE_USER
extern "C"
{
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/lpctypes.h>
#include <ndk/lpcfuncs.h>
}
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#include <d3d11.h>
#include <dxgi.h>

#include <windows.foundation.h>
#include <windows.system.h>
#include <windows.graphics.h>
#include <windows.graphics.directx.h>
#include <windows.graphics.directx.direct3d11.h>
#include <windows.security.authorization.appcapabilityaccess.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <reactos/dwmport.h>

#include <atomic>
#include <mutex>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>
#include <rt/async.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wg = ABI::Windows::Graphics;
namespace wgx = ABI::Windows::Graphics::DirectX;
namespace wgd = ABI::Windows::Graphics::DirectX::Direct3D11;
namespace wgc = ABI::Windows::Graphics::Capture;
namespace ws = ABI::Windows::System;
namespace wsa = ABI::Windows::Security::Authorization::AppCapabilityAccess;

using Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;

using GcItemClosedHandler = wf::ITypedEventHandler<wgc::GraphicsCaptureItem *, IInspectable *>;
using GcFrameArrivedHandler = wf::ITypedEventHandler<wgc::Direct3D11CaptureFramePool *, IInspectable *>;

/* dwmclient.cpp: a capture lives as long as the connection to the DWM it was started over */
class GcDwmConnection
{
public:
    GcDwmConnection() = default;
    GcDwmConnection(const GcDwmConnection &) = delete;
    GcDwmConnection &operator=(const GcDwmConnection &) = delete;
    ~GcDwmConnection();

    /* The section holds DWM_CAPTURE_SHARED; the DWM sets Event after each frame */
    HRESULT
    Start(
        _In_opt_ HWND Window,
        _In_opt_ HMONITOR Monitor,
        _In_ HANDLE Section,
        _In_ HANDLE Event);

    void Stop() noexcept;

private:
    HANDLE m_Port = nullptr;
    ULONG m_Capture = 0;
};

/* Whether a DWM answers, which every capture needs */
BOOL
GcIsDwmRunning(VOID) noexcept;

/* item.cpp */
class GcItem final : public rt::Object<GcItem, wgc::IGraphicsCaptureItem>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Graphics.Capture.GraphicsCaptureItem"; }

    GcItem(
        _In_opt_ HWND Window,
        _In_opt_ HMONITOR Monitor,
        _In_ const wg::SizeInt32 &Size) noexcept : Window(Window), Monitor(Monitor), m_Size(Size)
    {
    }

    STDMETHODIMP get_DisplayName(HSTRING *Value) override;
    STDMETHODIMP get_Size(wg::SizeInt32 *Value) override;
    STDMETHODIMP add_Closed(GcItemClosedHandler *Handler, EventRegistrationToken *Token) override;
    STDMETHODIMP remove_Closed(EventRegistrationToken Token) override;

    /* The window or monitor went away; Closed fires once */
    void RaiseClosed();

    const HWND Window;
    const HMONITOR Monitor;

private:
    wg::SizeInt32 m_Size;
    std::atomic<bool> m_Closed{ false };
    rt::EventSource<GcItemClosedHandler> m_ClosedEvent;
};

class GcSession;

/* framepool.cpp: the buffers frames land in, shared with the DWM through a section */
class GcFramePool final : public rt::Object<GcFramePool, wgc::IDirect3D11CaptureFramePool, wf::IClosable>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Graphics.Capture.Direct3D11CaptureFramePool"; }

    ~GcFramePool();

    static HRESULT
    Create(
        _In_ wgd::IDirect3DDevice *Device,
        _In_ wgx::DirectXPixelFormat Format,
        _In_ INT32 Count,
        _In_ wg::SizeInt32 Size,
        _In_opt_ ws::IDispatcherQueue *Queue,
        _Outptr_ wgc::IDirect3D11CaptureFramePool **Pool);

    STDMETHODIMP Recreate(wgd::IDirect3DDevice *Device, wgx::DirectXPixelFormat Format, INT32 Count, wg::SizeInt32 Size) override;
    STDMETHODIMP TryGetNextFrame(wgc::IDirect3D11CaptureFrame **Result) override;
    STDMETHODIMP add_FrameArrived(GcFrameArrivedHandler *Handler, EventRegistrationToken *Token) override;
    STDMETHODIMP remove_FrameArrived(EventRegistrationToken Token) override;
    STDMETHODIMP CreateCaptureSession(wgc::IGraphicsCaptureItem *Item, wgc::IGraphicsCaptureSession **Result) override;
    STDMETHODIMP get_DispatcherQueue(ws::IDispatcherQueue **Value) override;
    STDMETHODIMP Close() override;

    /* A session starts and stops the DWM's capture into this pool */
    HRESULT
    Attach(
        _In_ GcSession *Session,
        _Out_ HANDLE *Section,
        _Out_ HANDLE *Event);

    void
    Detach(
        _In_ GcSession *Session);

    void
    SetCursor(
        _In_ bool Enabled);

    /* A frame handed out by TryGetNextFrame gives its buffer back */
    void
    ReleaseSlot(
        _In_ LONG Generation,
        _In_ UINT Index);

    /* The DWM set the event: new frames, or the end of what is captured */
    void ProcessSignal();

    /* Where ProcessSignal runs: the pool's dispatcher queue, or the caller's thread */
    void DeliverSignal();

private:
    struct Buffer
    {
        rt::ComPtr<ID3D11Texture2D> Texture;
        rt::ComPtr<wgd::IDirect3DSurface> Surface;
    };

    HRESULT
    MakeBuffers(
        _In_ wgd::IDirect3DDevice *Device,
        _In_ wgx::DirectXPixelFormat Format,
        _In_ INT32 Count,
        _In_ wg::SizeInt32 Size,
        _Out_ std::vector<Buffer> &Made);

    /* Hands the DWM a new set of buffers; callers hold m_Lock */
    void Publish();

    HRESULT StartWatcher();

    std::mutex m_Lock;
    bool m_Closed = false;
    rt::ComPtr<ws::IDispatcherQueue> m_Queue;
    rt::ComPtr<wgd::IDirect3DDevice> m_Device;
    wgx::DirectXPixelFormat m_Format = wgx::DirectXPixelFormat_B8G8R8A8UIntNormalized;
    wg::SizeInt32 m_Size = {};
    std::vector<Buffer> m_Buffers;
    LONG m_Generation = 0;
    LONG64 m_Announced = 0;
    HANDLE m_Section = nullptr;
    PDWM_CAPTURE_SHARED m_Shared = nullptr;
    HANDLE m_Event = nullptr;
    HANDLE m_Stop = nullptr;
    GcSession *m_Session = nullptr;
    rt::ComPtr<IWeakReference> m_SessionReference;
    bool m_ClosedSeen = false;
    rt::EventSource<GcFrameArrivedHandler> m_FrameArrived;
};

/* session.cpp */
class GcSession final : public rt::Object<GcSession, wgc::IGraphicsCaptureSession, wgc::IGraphicsCaptureSession2,
                                          wgc::IGraphicsCaptureSession3, wf::IClosable>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Graphics.Capture.GraphicsCaptureSession"; }

    GcSession(
        _In_ GcFramePool *Pool,
        _In_ GcItem *Item) noexcept : m_Pool(Pool), m_Item(Item)
    {
    }

    ~GcSession();

    STDMETHODIMP StartCapture() override;
    STDMETHODIMP get_IsCursorCaptureEnabled(boolean *Value) override;
    STDMETHODIMP put_IsCursorCaptureEnabled(boolean Value) override;
    STDMETHODIMP get_IsBorderRequired(boolean *Value) override;
    STDMETHODIMP put_IsBorderRequired(boolean Value) override;
    STDMETHODIMP Close() override;

    /* What it captures is gone; the capture ends with it */
    void ItemClosed();

    /* The pool was closed under the session */
    void PoolClosed();

private:
    void Stop() noexcept;

    std::mutex m_Lock;
    rt::ComPtr<GcFramePool> m_Pool;
    rt::ComPtr<GcItem> m_Item;
    GcDwmConnection m_Connection;
    bool m_Started = false;
    bool m_Closed = false;
    bool m_Cursor = true;
    bool m_Border = true;
};

/* Factories, one per runtime class */
HRESULT GcCreateItemFactory(IActivationFactory **Factory) noexcept;
HRESULT GcCreateFramePoolFactory(IActivationFactory **Factory) noexcept;
HRESULT GcCreateSessionFactory(IActivationFactory **Factory) noexcept;
HRESULT GcCreateAccessFactory(IActivationFactory **Factory) noexcept;
