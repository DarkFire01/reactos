/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Composition, island and input site interfaces the content bridge and input exports talk to
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* combase ends the process with the error recorded; the headers do not declare it */
extern "C"
VOID
WINAPI
RoFailFastWithErrorContext(
    _In_ HRESULT Error);

namespace cwcomp
{
    /* Failures Windows treats as broken invariants end the process instead of returning */
    inline void
    FailFastOnError(
        _In_ HRESULT Status) noexcept
    {
        if (FAILED(Status))
            RoFailFastWithErrorContext(Status);
    }

    /* Windows.Foundation.Numerics.Vector3 */
    typedef struct _CW_VECTOR3
    {
        FLOAT X;
        FLOAT Y;
        FLOAT Z;
    } CW_VECTOR3;

    /* How an input site is tied to the window that hosts its island */
    typedef struct _CW_INPUT_SITE_OPTIONS
    {
        UINT64 WindowId;
        UINT32 Flags;
        BOOLEAN Hosted;
    } CW_INPUT_SITE_OPTIONS;

    /* Windows.UI.Composition.ICompositor, held only as a reference */
    struct __declspec(uuid("b403ca50-7f8c-4e83-985f-cc45060036d8")) __declspec(novtable) ICompositor : IInspectable
    {
    };

    /* Windows.UI.Composition.ICompositionBrush, passed through untouched */
    struct __declspec(uuid("ab0d7608-30c0-40e9-b568-b60a6bd1fb46")) __declspec(novtable) ICompositionBrush : IInspectable
    {
    };

    /* Windows.UI.Composition.Desktop.IDesktopWindowTarget, held only as a reference */
    struct __declspec(uuid("6329d6ca-3366-490e-9db3-25312929ac51")) __declspec(novtable) IDesktopWindowTarget : IInspectable
    {
    };

    /* Windows.UI.Composition.IVisual, up to the scale it is drawn at */
    struct __declspec(uuid("117e202d-a859-4c89-873b-c2aa566788e3")) __declspec(novtable) IVisual : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AnchorPoint(void *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AnchorPoint(UINT64 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BackfaceVisibility(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BackfaceVisibility(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BorderMode(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BorderMode(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CenterPoint(CW_VECTOR3 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CenterPoint(CW_VECTOR3 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Clip(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Clip(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CompositeMode(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CompositeMode(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsVisible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsVisible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Offset(CW_VECTOR3 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Offset(CW_VECTOR3 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Opacity(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Opacity(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Orientation(void *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Orientation(void *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Parent(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RotationAngle(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RotationAngle(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RotationAngleInDegrees(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RotationAngleInDegrees(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RotationAxis(CW_VECTOR3 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RotationAxis(CW_VECTOR3 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Scale(CW_VECTOR3 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Scale(CW_VECTOR3 Value) = 0;
    };

    /* Windows.UI.Composition.ICompositionSupportsSystemBackdrop */
    struct __declspec(uuid("397dafe4-b6c2-5bb9-951d-f5707de8b7bc")) __declspec(novtable) ICompositionSupportsSystemBackdrop : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SystemBackdrop(ICompositionBrush **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SystemBackdrop(ICompositionBrush *Value) = 0;
    };

    /* Windows.UI.Composition.Desktop.ICompositorDesktopInterop */
    struct __declspec(uuid("29e691fa-4567-4dca-b319-d0f207eb6807")) __declspec(novtable) ICompositorDesktopInterop : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE CreateDesktopWindowTarget(HWND Window, BOOL IsTopmost, IDesktopWindowTarget **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE EnsureOnThread(DWORD ThreadId) = 0;
    };

    /* Private visual controls: the scale it rasterizes at and the input sink it feeds */
    struct __declspec(uuid("92179cc0-ae1f-48bc-a354-8f7a8800f2fb")) __declspec(novtable) IVisualPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Unused6() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetRasterizationScale(FLOAT Scale) = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused8() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetInputSink(HANDLE *Sink) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetInputSink(HANDLE Sink) = 0;
    };

    /* Private side of a window target, which takes the visual tree it presents */
    struct __declspec(uuid("da5d6502-31dd-5bfe-bd07-99f4e5bb5098")) __declspec(novtable) ITargetPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Unused6() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetRoot(IVisual *Root) = 0;
    };

    /* The site an island is placed in, owned by the window hosting it */
    struct __declspec(novtable) IVisualIslandSite : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Unused6() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetSize(wf::Size Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused8() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsVisible(boolean Visible) = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused10() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetRootVisual(IVisual **Root) = 0;
    };

    /* The island site as islands see it, passed to the island statics */
    struct __declspec(uuid("53ceb831-5efc-5d85-a40a-d203a22dcdc5")) __declspec(novtable) IIslandSite : IInspectable
    {
    };

    /* Private compositor side that makes island sites */
    struct __declspec(uuid("d1d6b44a-72fa-4fa1-ba27-a5f207cb37ca")) __declspec(novtable) ICompositorIslandPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateVisualIslandSite(IVisualIslandSite **Site) = 0;
    };

    /* Windows.UI.Composition.CompositionIslandEnvironment, as made by its statics */
    struct __declspec(novtable) IIslandEnvironment : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Unused6() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused7() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused8() = 0;
        virtual HRESULT STDMETHODCALLTYPE ChangeValues(CW_VECTOR3 Orientation, FLOAT RasterizationScale, FLOAT DisplayScale) = 0;
    };

    struct __declspec(uuid("132e54b7-bd29-5cf0-b131-c1dea47235ec")) __declspec(novtable) IIslandEnvironmentStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Create(IIslandEnvironment **Environment) = 0;
    };

    /* Private side of an island environment, told which window context it lives in */
    struct __declspec(uuid("17e461da-2b3a-5a16-b930-43fd81fac891")) __declspec(novtable) IIslandEnvironmentPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Unused6() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetWindowContext(IInspectable *Context) = 0;
    };

    /* What a content root hands out to be placed in a site */
    struct __declspec(uuid("603381cb-2327-5454-919d-a61c5dc4a7d9")) __declspec(novtable) IContentRootPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetInputContent(IInspectable **Content) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetIsland(IInspectable **Island) = 0;
    };

    struct __declspec(uuid("9d031780-ae09-5272-80e0-50a215c0baf0")) __declspec(novtable) IContentIsland : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Unused6() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused7() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused8() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused9() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetEnvironment(IIslandEnvironment *Environment) = 0;
    };

    /* Input side of a content root, connected to an input site */
    struct __declspec(uuid("cfb32fa7-5399-5f3d-82ba-9641f106ffcd")) __declspec(novtable) IContentInput : IInspectable
    {
    };

    /* Windows.UI.Composition.CompositionIsland statics */
    struct __declspec(uuid("77fcc60e-69bd-4d67-8fab-e9787219b184")) __declspec(novtable) IIslandStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE PlaceInSite(IIslandSite *Site, IContentIsland *Island) = 0;
    };

    /* Windows.UI.Internal.Input.InputSite, as made for an island site */
    struct __declspec(novtable) IInputSite : IInspectable
    {
    };

    struct __declspec(uuid("73f80911-7a51-5b0f-906b-f6402ea6c3cb")) __declspec(novtable) IInputSiteStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Unused6() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused7() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused8() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused9() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused10() = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused11() = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateForIslandSite(IVisualIslandSite *Site, CW_INPUT_SITE_OPTIONS Options, IInputSite **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused13() = 0;
        virtual HRESULT STDMETHODCALLTYPE ConnectContent(IInputSite *Site, IContentInput *Content) = 0;
    };

    /* Window messages an input site needs from the window that hosts its island */
    struct __declspec(uuid("2fa55138-c366-4152-bc84-b2741a728602")) __declspec(novtable) IInputSiteWindowSink : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE OnActivated(boolean *Handled) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnResized(INT32 Width, INT32 Height) = 0;
    };

    /* Windows.Foundation.EventHandler<IInspectable> */
    struct __declspec(uuid("c50898f6-c536-5f47-8583-8b2c2438a13b")) __declspec(novtable) IInspectableEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, IInspectable *Args) = 0;
    };
}
