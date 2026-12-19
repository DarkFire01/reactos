/*
 * PROJECT:     ReactOS Remote Desktop Indirect Display Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Swapchain assignment and frame processing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "rdpiddp.h"

typedef HRESULT (WINAPI *PFN_RDPIDD_CREATE_DXGI_FACTORY1)(
    _In_ REFIID Riid,
    _Out_ void **Factory);

/* SetGpuRealtimePriority values */
#define RDPIDD_GPU_PRIORITY_HARDWARE    1
#define RDPIDD_GPU_PRIORITY_ALWAYS      2

static
VOID
RdpIddSwapChainClose(
    _Inout_ PRDPIDD_SWAPCHAIN SwapChain)
{
    IDDCX_SWAPCHAIN Handle;

    Handle = (IDDCX_SWAPCHAIN)InterlockedExchangePointer((PVOID *)&SwapChain->SwapChain, NULL);
    if (Handle != NULL)
        WdfObjectDelete((WDFOBJECT)Handle);
}

/**
 * @brief
 * Frame consumer seam. The encoding processor would take the surface and dirty rects from here.
 */
static
VOID
RdpIddFrameSink(
    _Inout_ PRDPIDD_SWAPCHAIN SwapChain,
    _In_ const IDDCX_METADATA2 *MetaData,
    _In_reads_(RectCount) const RECT *Rects,
    _In_ UINT RectCount)
{
    if (SwapChain->FirstFrameSeen)
        return;

    DPRINT1("RdpIdd: frame %u for connector %lu, %u dirty rects, first (%ld,%ld)-(%ld,%ld), %s surface\n",
            MetaData->PresentationFrameNumber,
            SwapChain->Monitor->ConnectorIndex,
            RectCount,
            RectCount ? Rects[0].left : 0,
            RectCount ? Rects[0].top : 0,
            RectCount ? Rects[0].right : 0,
            RectCount ? Rects[0].bottom : 0,
            SwapChain->SystemMemory ? "system memory" : "GPU");
}

static
VOID
RdpIddSwapChainFrame(
    _Inout_ PRDPIDD_SWAPCHAIN SwapChain,
    _In_ const IDDCX_METADATA2 *MetaData)
{
    IDARG_IN_GETDIRTYRECTS In;
    IDARG_OUT_GETDIRTYRECTS Out;
    RECT *Rects;
    UINT RectCount = 0;
    HRESULT Result;

    if (!SwapChain->FirstFrameSeen)
    {
        DPRINT1("RdpIdd: first frame acquired on connector %lu, frame %u\n",
                SwapChain->Monitor->ConnectorIndex, MetaData->PresentationFrameNumber);
    }

    if (MetaData->DirtyRectCount != 0)
    {
        if (MetaData->DirtyRectCount > SwapChain->DirtyCapacity)
        {
            Rects = (RECT *)HeapAlloc(GetProcessHeap(), 0, MetaData->DirtyRectCount * sizeof(*Rects));
            if (Rects != NULL)
            {
                if (SwapChain->DirtyRects != NULL)
                    HeapFree(GetProcessHeap(), 0, SwapChain->DirtyRects);
                SwapChain->DirtyRects = Rects;
                SwapChain->DirtyCapacity = MetaData->DirtyRectCount;
            }
        }

        if (SwapChain->DirtyRects != NULL)
        {
            In.DirtyRectInCount = min(MetaData->DirtyRectCount, SwapChain->DirtyCapacity);
            In.pDirtyRects = SwapChain->DirtyRects;
            Out.DirtyRectOutCount = 0;

            Result = IddCxSwapChainGetDirtyRects(SwapChain->SwapChain, &In, &Out);
            if (SUCCEEDED(Result))
                RectCount = Out.DirtyRectOutCount;
            else
                DPRINT1("RdpIdd: IddCxSwapChainGetDirtyRects failed (0x%08lx)\n", Result);
        }
    }

    RdpIddFrameSink(SwapChain, MetaData, SwapChain->DirtyRects, RectCount);
    SwapChain->FirstFrameSeen = TRUE;

    Result = IddCxSwapChainFinishedProcessingFrame(SwapChain->SwapChain);
    if (FAILED(Result))
        DPRINT1("RdpIdd: IddCxSwapChainFinishedProcessingFrame failed (0x%08lx)\n", Result);
}

static
DWORD
WINAPI
RdpIddSwapChainThread(
    _In_ LPVOID Parameter)
{
    PRDPIDD_SWAPCHAIN SwapChain = (PRDPIDD_SWAPCHAIN)Parameter;
    IDARG_IN_RELEASEANDACQUIREBUFFER2 In;
    IDARG_OUT_RELEASEANDACQUIREBUFFER2 Out;
    HANDLE Waits[2];
    DWORD Wait;
    HRESULT Result;

    Waits[0] = SwapChain->StopEvent;
    Waits[1] = SwapChain->SurfaceEvent;

    for (;;)
    {
        RtlZeroMemory(&In, sizeof(In));
        In.Size = sizeof(In);
        In.AcquireSystemMemoryBuffer = SwapChain->SystemMemory;
        In.pD3D12CommandQueue = NULL;

        RtlZeroMemory(&Out, sizeof(Out));
        Result = IddCxSwapChainReleaseAndAcquireBuffer2(SwapChain->SwapChain, &In, &Out);
        if (Result == E_PENDING)
        {
            Wait = WaitForMultipleObjects(RTL_NUMBER_OF(Waits), Waits, FALSE, INFINITE);
            if (Wait == WAIT_OBJECT_0 + 1)
                continue;
            break;
        }

        if (FAILED(Result))
        {
            /* Giving the swapchain back lets the OS assign a new one */
            DPRINT1("RdpIdd: IddCxSwapChainReleaseAndAcquireBuffer2 failed (0x%08lx)\n", Result);
            RdpIddSwapChainClose(SwapChain);
            break;
        }

        RdpIddSwapChainFrame(SwapChain, &Out.MetaData);

        if (WaitForSingleObject(SwapChain->StopEvent, 0) == WAIT_OBJECT_0)
            break;
    }

    return 0;
}

/**
 * @brief
 * Creates the D3D11 device frames are processed on, on the adapter the OS renders with.
 */
static
HRESULT
RdpIddSwapChainCreateDevice(
    _Inout_ PRDPIDD_SWAPCHAIN SwapChain,
    _In_ LUID RenderLuid,
    _Out_ PBOOLEAN Warp)
{
    PFN_RDPIDD_CREATE_DXGI_FACTORY1 CreateFactory;
    PFN_D3D11_CREATE_DEVICE CreateDevice;
    IDXGIFactory1 *Factory = NULL;
    IDXGIFactory4 *Factory4 = NULL;
    IDXGIAdapter1 *Adapter = NULL;
    DXGI_ADAPTER_DESC1 Desc;
    HRESULT Result;

    *Warp = FALSE;

    SwapChain->DxgiModule = LoadLibraryW(L"dxgi.dll");
    SwapChain->D3D11Module = LoadLibraryW(L"d3d11.dll");
    if (SwapChain->DxgiModule == NULL || SwapChain->D3D11Module == NULL)
        return HRESULT_FROM_WIN32(GetLastError());

    CreateFactory = (PFN_RDPIDD_CREATE_DXGI_FACTORY1)GetProcAddress(SwapChain->DxgiModule, "CreateDXGIFactory1");
    CreateDevice = (PFN_D3D11_CREATE_DEVICE)GetProcAddress(SwapChain->D3D11Module, "D3D11CreateDevice");
    if (CreateFactory == NULL || CreateDevice == NULL)
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

    Result = CreateFactory(IID_IDXGIFactory1, (void **)&Factory);
    if (FAILED(Result))
        return Result;

    Result = Factory->QueryInterface(IID_IDXGIFactory4, (void **)&Factory4);
    if (SUCCEEDED(Result))
    {
        Result = Factory4->EnumAdapterByLuid(RenderLuid, IID_IDXGIAdapter1, (void **)&Adapter);
        Factory4->Release();
    }
    Factory->Release();
    if (FAILED(Result))
        return Result;

    if (SUCCEEDED(Adapter->GetDesc1(&Desc)))
        *Warp = (Desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ? TRUE : FALSE;

    Result = CreateDevice(Adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                          NULL, 0, D3D11_SDK_VERSION, &SwapChain->Device, NULL, &SwapChain->Context);
    Adapter->Release();
    if (FAILED(Result))
        return Result;

    return SwapChain->Device->QueryInterface(IID_IDXGIDevice, (void **)&SwapChain->DxgiDevice);
}

/* Hands the device to IddCx and applies the per swapchain settings */
static
HRESULT
RdpIddSwapChainSetup(
    _Inout_ PRDPIDD_SWAPCHAIN SwapChain,
    _In_ const IDARG_IN_SETSWAPCHAIN *pInArgs)
{
    PRDPIDD_ADAPTER Adapter = SwapChain->Monitor->Adapter;
    IDARG_IN_SWAPCHAINSETDEVICE Device;
    IDARG_IN_SETREALTIMEGPUPRIORITY Priority;
    BOOLEAN Warp;
    HRESULT Result;

    Result = RdpIddSwapChainCreateDevice(SwapChain, pInArgs->RenderAdapterLuid, &Warp);
    if (FAILED(Result))
    {
        DPRINT1("RdpIdd: no D3D device on adapter %08lx:%08lx (0x%08lx)\n",
                pInArgs->RenderAdapterLuid.HighPart, pInArgs->RenderAdapterLuid.LowPart, Result);
        return Result;
    }

    Device.pDevice = SwapChain->DxgiDevice;
    Result = IddCxSwapChainSetDevice(SwapChain->SwapChain, &Device);
    if (FAILED(Result))
    {
        DPRINT1("RdpIdd: IddCxSwapChainSetDevice failed (0x%08lx)\n", Result);
        return Result;
    }

    if (Adapter->GpuPriorityMode == RDPIDD_GPU_PRIORITY_ALWAYS ||
        (Adapter->GpuPriorityMode == RDPIDD_GPU_PRIORITY_HARDWARE && !Warp))
    {
        Priority.pDevice = SwapChain->DxgiDevice;
        Result = IddCxSetRealtimeGPUPriority(SwapChain->SwapChain, &Priority);
        if (FAILED(Result) && Result != E_NOTIMPL)
            DPRINT1("RdpIdd: IddCxSetRealtimeGPUPriority failed (0x%08lx)\n", Result);
    }

    RdpIddSwapChainApplyReencodeCount(SwapChain, Adapter->ReencodeFrameCount);

    SwapChain->SystemMemory = FALSE;
    Result = IddCxSwapChainInSystemMemory(SwapChain->SwapChain, &SwapChain->SystemMemory);
    if (FAILED(Result))
    {
        DPRINT1("RdpIdd: IddCxSwapChainInSystemMemory failed (0x%08lx)\n", Result);
        SwapChain->SystemMemory = FALSE;
    }

    return S_OK;
}

VOID
RdpIddSwapChainApplyReencodeCount(
    _In_ PRDPIDD_SWAPCHAIN SwapChain,
    _In_ ULONG Count)
{
    PRDPIDD_ADAPTER Adapter = SwapChain->Monitor->Adapter;
    HRESULT Result;

    if (Adapter == NULL || SwapChain->SwapChain == NULL ||
        !(Adapter->OsFeatures & IDDCX_DEVICE_FEATURES_1_11_UPDATE_REENCODE_COUNT))
    {
        return;
    }

    Result = IddCxSwapChainUpdateStaticDesktopReencodeFrameCount(SwapChain->SwapChain, Count);
    if (FAILED(Result))
        DPRINT1("RdpIdd: reencode frame count %lu not applied (0x%08lx)\n", Count, Result);
}

/**
 * @brief
 * Stops the frame thread and releases everything the swapchain holds.
 */
VOID
RdpIddSwapChainDestroy(
    _In_ PRDPIDD_SWAPCHAIN SwapChain)
{
    if (SwapChain->Thread != NULL)
    {
        SetEvent(SwapChain->StopEvent);
        WaitForSingleObject(SwapChain->Thread, INFINITE);
        CloseHandle(SwapChain->Thread);
    }

    RdpIddSwapChainClose(SwapChain);

    if (SwapChain->DxgiDevice != NULL)
        SwapChain->DxgiDevice->Release();
    if (SwapChain->Context != NULL)
        SwapChain->Context->Release();
    if (SwapChain->Device != NULL)
        SwapChain->Device->Release();
    if (SwapChain->D3D11Module != NULL)
        FreeLibrary(SwapChain->D3D11Module);
    if (SwapChain->DxgiModule != NULL)
        FreeLibrary(SwapChain->DxgiModule);
    if (SwapChain->StopEvent != NULL)
        CloseHandle(SwapChain->StopEvent);
    if (SwapChain->DirtyRects != NULL)
        HeapFree(GetProcessHeap(), 0, SwapChain->DirtyRects);

    HeapFree(GetProcessHeap(), 0, SwapChain);
}

NTSTATUS
NTAPI
RdpIddEvtMonitorAssignSwapChain(
    _In_ IDDCX_MONITOR MonitorObject,
    _In_ const IDARG_IN_SETSWAPCHAIN *pInArgs)
{
    PRDPIDD_MONITOR Monitor = RdpIddGetMonitorContext(MonitorObject)->Monitor;
    PRDPIDD_SWAPCHAIN SwapChain;
    PRDPIDD_SWAPCHAIN Old;
    HRESULT Result;

    if (Monitor == NULL)
        return STATUS_INVALID_DEVICE_STATE;

    EnterCriticalSection(&Monitor->Lock);
    if (Monitor->Departing)
    {
        LeaveCriticalSection(&Monitor->Lock);
        return RdpIddStatusFromHr(HRESULT_FROM_WIN32(ERROR_OPERATION_ABORTED));
    }
    Old = Monitor->SwapChain;
    Monitor->SwapChain = NULL;
    LeaveCriticalSection(&Monitor->Lock);

    if (Old != NULL)
        RdpIddSwapChainDestroy(Old);

    DPRINT1("RdpIdd: swapchain assigned to connector %lu, render adapter %08lx:%08lx\n",
            Monitor->ConnectorIndex, pInArgs->RenderAdapterLuid.HighPart, pInArgs->RenderAdapterLuid.LowPart);

    if (Monitor->Adapter != NULL && Monitor->Adapter->SessionKind == RDPIDD_SESSION_CONTAINER)
        RdpIddAdapterReportCritical(Monitor->Adapter, 3, 1);

    SwapChain = (PRDPIDD_SWAPCHAIN)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*SwapChain));
    if (SwapChain == NULL)
    {
        WdfObjectDelete((WDFOBJECT)pInArgs->hSwapChain);
        return STATUS_SUCCESS;
    }

    SwapChain->Monitor = Monitor;
    SwapChain->SwapChain = pInArgs->hSwapChain;
    SwapChain->SurfaceEvent = pInArgs->hNextSurfaceAvailable;

    Result = RdpIddSwapChainSetup(SwapChain, pInArgs);
    if (SUCCEEDED(Result))
    {
        SwapChain->StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (SwapChain->StopEvent != NULL)
            SwapChain->Thread = CreateThread(NULL, 0, RdpIddSwapChainThread, SwapChain, 0, NULL);
        if (SwapChain->Thread == NULL)
            Result = HRESULT_FROM_WIN32(GetLastError());
    }

    /* A swapchain that cannot be processed is handed back to the OS */
    if (FAILED(Result))
    {
        RdpIddSwapChainDestroy(SwapChain);
        return STATUS_SUCCESS;
    }

    EnterCriticalSection(&Monitor->Lock);
    Monitor->SwapChain = SwapChain;
    LeaveCriticalSection(&Monitor->Lock);

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RdpIddEvtMonitorUnassignSwapChain(
    _In_ IDDCX_MONITOR MonitorObject)
{
    PRDPIDD_MONITOR Monitor = RdpIddGetMonitorContext(MonitorObject)->Monitor;
    PRDPIDD_SWAPCHAIN SwapChain;

    if (Monitor == NULL)
        return STATUS_SUCCESS;

    EnterCriticalSection(&Monitor->Lock);
    SwapChain = Monitor->SwapChain;
    Monitor->SwapChain = NULL;
    LeaveCriticalSection(&Monitor->Lock);

    DPRINT1("RdpIdd: swapchain unassigned from connector %lu\n", Monitor->ConnectorIndex);

    if (SwapChain != NULL)
        RdpIddSwapChainDestroy(SwapChain);

    return STATUS_SUCCESS;
}
