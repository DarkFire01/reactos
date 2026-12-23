/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.UI.Core.TextInput.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <wingdi.h>
#include <winuser.h>
#include <winnls.h>
#include <imm.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.ui.h>
#include <windows.ui.core.h>
#include <corewindow.h>

#include <algorithm>
#include <functional>
#include <map>
#include <mutex>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>
#include <rt/async.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wuc = ABI::Windows::UI::Core;

/* The parts of Windows.Globalization the text services hand out */
namespace ABI::Windows::Globalization
{
    struct __declspec(uuid("ea79a752-f7c2-4265-b1bd-c4dec4e4f080")) __declspec(novtable) ILanguage : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LanguageTag(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NativeName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Script(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("9b0252ac-0c27-44f8-b792-9793fb66c63e")) __declspec(novtable) ILanguageFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateLanguage(HSTRING LanguageTag, ILanguage **Result) = 0;
    };
}

namespace wg = ABI::Windows::Globalization;

namespace ABI::Windows::UI::Text
{
    enum UnderlineType : int
    {
        UnderlineType_Undefined = 0,
        UnderlineType_None = 1,
        UnderlineType_Single = 2,
        UnderlineType_Words = 3,
        UnderlineType_Double = 4,
        UnderlineType_Dotted = 5,
        UnderlineType_Dash = 6,
        UnderlineType_DashDot = 7,
        UnderlineType_DashDotDot = 8,
        UnderlineType_Wave = 9,
        UnderlineType_Thick = 10,
        UnderlineType_Thin = 11
    };
}

namespace ABI::Windows::UI::ViewManagement
{
    enum UIElementType : int
    {
        UIElementType_ActiveCaption = 0,
        UIElementType_Background = 1,
        UIElementType_ButtonFace = 2,
        UIElementType_ButtonText = 3,
        UIElementType_CaptionText = 4,
        UIElementType_GrayText = 5,
        UIElementType_Highlight = 6,
        UIElementType_HighlightText = 7,
        UIElementType_Hotlight = 8,
        UIElementType_InactiveCaption = 9,
        UIElementType_InactiveCaptionText = 10,
        UIElementType_Window = 11,
        UIElementType_WindowText = 12
    };
}

/* Windows.UI.Text.Core as the ABI lays it out */
namespace ABI::Windows::UI::Text::Core
{
    struct CoreTextRange
    {
        INT32 StartCaretPosition;
        INT32 EndCaretPosition;
    };

    enum CoreTextInputScope : int
    {
        CoreTextInputScope_Default = 0,
        CoreTextInputScope_Password = 31,
        CoreTextInputScope_PasswordNumeric = 63,
        CoreTextInputScope_PinNumeric = 64,
        CoreTextInputScope_PinAlphanumeric = 65
    };

    enum CoreTextInputPaneDisplayPolicy : int
    {
        CoreTextInputPaneDisplayPolicy_Automatic = 0,
        CoreTextInputPaneDisplayPolicy_Manual = 1
    };

    enum CoreTextFormatUpdatingReason : int
    {
        CoreTextFormatUpdatingReason_None = 0,
        CoreTextFormatUpdatingReason_CompositionUnconverted = 1,
        CoreTextFormatUpdatingReason_CompositionConverted = 2,
        CoreTextFormatUpdatingReason_CompositionTargetUnconverted = 3,
        CoreTextFormatUpdatingReason_CompositionTargetConverted = 4
    };

    enum CoreTextFormatUpdatingResult : int
    {
        CoreTextFormatUpdatingResult_Succeeded = 0,
        CoreTextFormatUpdatingResult_Failed = 1
    };

    enum CoreTextSelectionUpdatingResult : int
    {
        CoreTextSelectionUpdatingResult_Succeeded = 0,
        CoreTextSelectionUpdatingResult_Failed = 1
    };

    enum CoreTextTextUpdatingResult : int
    {
        CoreTextTextUpdatingResult_Succeeded = 0,
        CoreTextTextUpdatingResult_Failed = 1
    };

    class CoreTextEditContext;
    class CoreTextServicesManager;
    class CoreTextTextRequestedEventArgs;
    class CoreTextSelectionRequestedEventArgs;
    class CoreTextLayoutRequestedEventArgs;
    class CoreTextTextUpdatingEventArgs;
    class CoreTextSelectionUpdatingEventArgs;
    class CoreTextFormatUpdatingEventArgs;
    class CoreTextCompositionStartedEventArgs;
    class CoreTextCompositionCompletedEventArgs;
    class CoreTextCompositionSegment;

    struct ICoreTextEditContext;
    struct ICoreTextServicesManager;
    struct ICoreTextTextRequestedEventArgs;
    struct ICoreTextSelectionRequestedEventArgs;
    struct ICoreTextLayoutRequestedEventArgs;
    struct ICoreTextTextUpdatingEventArgs;
    struct ICoreTextSelectionUpdatingEventArgs;
    struct ICoreTextFormatUpdatingEventArgs;
    struct ICoreTextCompositionStartedEventArgs;
    struct ICoreTextCompositionCompletedEventArgs;
    struct ICoreTextCompositionSegment;
}

namespace wutc = ABI::Windows::UI::Text::Core;

/* Windows.UI.ViewManagement.Core as the ABI lays it out */
namespace ABI::Windows::UI::ViewManagement::Core
{
    enum CoreInputViewKind : int
    {
        CoreInputViewKind_Default = 0,
        CoreInputViewKind_Keyboard = 1,
        CoreInputViewKind_Handwriting = 2,
        CoreInputViewKind_Emoji = 3,
        CoreInputViewKind_Symbols = 4,
        CoreInputViewKind_Clipboard = 5,
        CoreInputViewKind_Dictation = 6,
        CoreInputViewKind_Gamepad = 7
    };

    enum CoreInputViewOcclusionKind : int
    {
        CoreInputViewOcclusionKind_Docked = 0,
        CoreInputViewOcclusionKind_Floating = 1,
        CoreInputViewOcclusionKind_Overlay = 2
    };

    enum CoreInputViewXYFocusTransferDirection : int
    {
        CoreInputViewXYFocusTransferDirection_Up = 0,
        CoreInputViewXYFocusTransferDirection_Right = 1,
        CoreInputViewXYFocusTransferDirection_Down = 2,
        CoreInputViewXYFocusTransferDirection_Left = 3
    };

    class CoreInputView;
    class CoreFrameworkInputView;
    class CoreInputViewOcclusion;
    class CoreInputViewOcclusionsChangedEventArgs;
    class CoreInputViewTransferringXYFocusEventArgs;
    class CoreInputViewShowingEventArgs;
    class CoreInputViewHidingEventArgs;
    class CoreInputViewAnimationStartingEventArgs;
    class CoreFrameworkInputViewAnimationStartingEventArgs;
    class CoreFrameworkInputViewOcclusionsChangedEventArgs;

    struct ICoreInputView;
    struct ICoreFrameworkInputView;
    struct ICoreInputViewOcclusion;
    struct ICoreInputViewOcclusionsChangedEventArgs;
    struct ICoreInputViewTransferringXYFocusEventArgs;
    struct ICoreInputViewShowingEventArgs;
    struct ICoreInputViewHidingEventArgs;
    struct ICoreInputViewAnimationStartingEventArgs;
    struct ICoreFrameworkInputViewAnimationStartingEventArgs;
    struct ICoreFrameworkInputViewOcclusionsChangedEventArgs;
}

namespace wuvc = ABI::Windows::UI::ViewManagement::Core;

/* Generic instances, with the pinterface IIDs of the Windows SDK */
namespace ABI::Windows::Foundation
{
#define CTI_TYPED_HANDLER(Guid, Sender, SenderAbi, Args, ArgsAbi)                                                              \
    template <>                                                                                                                \
    struct __declspec(uuid(Guid)) __declspec(novtable) ITypedEventHandler<Sender *, Args *>                                    \
        : ITypedEventHandler_impl<Internal::AggregateType<Sender *, SenderAbi *>, Internal::AggregateType<Args *, ArgsAbi *>> \
    {                                                                                                                          \
    }

#define CTI_TYPED_HANDLER_OBJECT(Guid, Sender, SenderAbi)                                                   \
    template <>                                                                                             \
    struct __declspec(uuid(Guid)) __declspec(novtable) ITypedEventHandler<Sender *, IInspectable *>         \
        : ITypedEventHandler_impl<Internal::AggregateType<Sender *, SenderAbi *>, IInspectable *>           \
    {                                                                                                       \
    }

    CTI_TYPED_HANDLER("c7e08176-4134-50b7-bc73-729e9f9ad22a", wutc::CoreTextEditContext, wutc::ICoreTextEditContext,
                      wutc::CoreTextTextRequestedEventArgs, wutc::ICoreTextTextRequestedEventArgs);
    CTI_TYPED_HANDLER("882e51e1-f4a3-57e5-9392-6a8c38579181", wutc::CoreTextEditContext, wutc::ICoreTextEditContext,
                      wutc::CoreTextSelectionRequestedEventArgs, wutc::ICoreTextSelectionRequestedEventArgs);
    CTI_TYPED_HANDLER("1a5f5596-561c-57f6-a4ff-cb85013c6544", wutc::CoreTextEditContext, wutc::ICoreTextEditContext,
                      wutc::CoreTextLayoutRequestedEventArgs, wutc::ICoreTextLayoutRequestedEventArgs);
    CTI_TYPED_HANDLER("fd896a84-df7c-50d5-9167-58f616bddb6e", wutc::CoreTextEditContext, wutc::ICoreTextEditContext,
                      wutc::CoreTextTextUpdatingEventArgs, wutc::ICoreTextTextUpdatingEventArgs);
    CTI_TYPED_HANDLER("6b140a40-d461-555a-b6eb-5dbb8e2101e5", wutc::CoreTextEditContext, wutc::ICoreTextEditContext,
                      wutc::CoreTextSelectionUpdatingEventArgs, wutc::ICoreTextSelectionUpdatingEventArgs);
    CTI_TYPED_HANDLER("3e4ef599-4cc2-5248-bf2d-13f17613b0a6", wutc::CoreTextEditContext, wutc::ICoreTextEditContext,
                      wutc::CoreTextFormatUpdatingEventArgs, wutc::ICoreTextFormatUpdatingEventArgs);
    CTI_TYPED_HANDLER("e671d625-5b59-57e6-a92e-40009507853a", wutc::CoreTextEditContext, wutc::ICoreTextEditContext,
                      wutc::CoreTextCompositionStartedEventArgs, wutc::ICoreTextCompositionStartedEventArgs);
    CTI_TYPED_HANDLER("a2d7059e-68ed-5260-8d8e-1dcf3d25d663", wutc::CoreTextEditContext, wutc::ICoreTextEditContext,
                      wutc::CoreTextCompositionCompletedEventArgs, wutc::ICoreTextCompositionCompletedEventArgs);
    CTI_TYPED_HANDLER_OBJECT("ef53b467-c472-5b59-a827-38adc3a9d326", wutc::CoreTextEditContext, wutc::ICoreTextEditContext);
    CTI_TYPED_HANDLER_OBJECT("112fb01d-260a-51c6-9198-5db3e6e9ef3d", wutc::CoreTextServicesManager, wutc::ICoreTextServicesManager);

    CTI_TYPED_HANDLER("5adecf04-edd1-5133-abc7-582a027f09bb", wuvc::CoreInputView, wuvc::ICoreInputView,
                      wuvc::CoreInputViewOcclusionsChangedEventArgs, wuvc::ICoreInputViewOcclusionsChangedEventArgs);
    CTI_TYPED_HANDLER("881e8198-7ff6-5cd9-8a64-6dd4292267ad", wuvc::CoreInputView, wuvc::ICoreInputView,
                      wuvc::CoreInputViewTransferringXYFocusEventArgs, wuvc::ICoreInputViewTransferringXYFocusEventArgs);
    CTI_TYPED_HANDLER("a300e2f9-737b-5330-8ea2-68e7a3aaedb2", wuvc::CoreInputView, wuvc::ICoreInputView,
                      wuvc::CoreInputViewShowingEventArgs, wuvc::ICoreInputViewShowingEventArgs);
    CTI_TYPED_HANDLER("3188afc6-4b93-58a0-b5b0-cbed65be0c7e", wuvc::CoreInputView, wuvc::ICoreInputView,
                      wuvc::CoreInputViewHidingEventArgs, wuvc::ICoreInputViewHidingEventArgs);
    CTI_TYPED_HANDLER("070cc1cf-2c3a-5e23-a0aa-0dabe6d4d27e", wuvc::CoreInputView, wuvc::ICoreInputView,
                      wuvc::CoreInputViewAnimationStartingEventArgs, wuvc::ICoreInputViewAnimationStartingEventArgs);
    CTI_TYPED_HANDLER_OBJECT("2bc0e7f6-c772-56e0-9439-650666c78d0c", wuvc::CoreInputView, wuvc::ICoreInputView);
    CTI_TYPED_HANDLER("cfd46669-0e5a-5c60-a8a2-dc2d899789da", wuvc::CoreFrameworkInputView, wuvc::ICoreFrameworkInputView,
                      wuvc::CoreFrameworkInputViewAnimationStartingEventArgs, wuvc::ICoreFrameworkInputViewAnimationStartingEventArgs);
    CTI_TYPED_HANDLER("d081e63b-b7c7-5859-8a08-bb19bf0c90b2", wuvc::CoreFrameworkInputView, wuvc::ICoreFrameworkInputView,
                      wuvc::CoreFrameworkInputViewOcclusionsChangedEventArgs, wuvc::ICoreFrameworkInputViewOcclusionsChangedEventArgs);

#undef CTI_TYPED_HANDLER
#undef CTI_TYPED_HANDLER_OBJECT

    template <>
    struct __declspec(uuid("1b63ec17-7b2b-59fe-ab9d-b60ea4f9c9b8")) __declspec(novtable) IReference<ABI::Windows::UI::Text::UnderlineType>
        : IReference_impl<ABI::Windows::UI::Text::UnderlineType>
    {
    };

    template <>
    struct __declspec(uuid("e17e08c9-7deb-51d1-8487-334eb3fe4691")) __declspec(novtable) IReference<ABI::Windows::UI::ViewManagement::UIElementType>
        : IReference_impl<ABI::Windows::UI::ViewManagement::UIElementType>
    {
    };
}

namespace ABI::Windows::Foundation::Collections
{
    template <>
    struct __declspec(uuid("39b4528d-2370-57fa-b5d4-b5a2079a7cea")) __declspec(novtable) IIterator<wutc::CoreTextCompositionSegment *>
        : IIterator_impl<ABI::Windows::Foundation::Internal::AggregateType<wutc::CoreTextCompositionSegment *, wutc::ICoreTextCompositionSegment *>>
    {
    };

    template <>
    struct __declspec(uuid("38372bd2-d3fe-5ad2-9d39-d166b68e78e7")) __declspec(novtable) IIterable<wutc::CoreTextCompositionSegment *>
        : IIterable_impl<ABI::Windows::Foundation::Internal::AggregateType<wutc::CoreTextCompositionSegment *, wutc::ICoreTextCompositionSegment *>>
    {
    };

    template <>
    struct __declspec(uuid("214b64ff-cf4d-5dd4-932a-7bc66e69036e")) __declspec(novtable) IVectorView<wutc::CoreTextCompositionSegment *>
        : IVectorView_impl<ABI::Windows::Foundation::Internal::AggregateType<wutc::CoreTextCompositionSegment *, wutc::ICoreTextCompositionSegment *>>
    {
    };

    template <>
    struct __declspec(uuid("e0963578-a246-5680-86d1-27519423e212")) __declspec(novtable) IVectorView<wuvc::CoreInputViewOcclusion *>
        : IVectorView_impl<ABI::Windows::Foundation::Internal::AggregateType<wuvc::CoreInputViewOcclusion *, wuvc::ICoreInputViewOcclusion *>>
    {
    };
}

namespace ABI::Windows::UI::Text::Core
{
    using TextRequestedHandler = wf::ITypedEventHandler<CoreTextEditContext *, CoreTextTextRequestedEventArgs *>;
    using SelectionRequestedHandler = wf::ITypedEventHandler<CoreTextEditContext *, CoreTextSelectionRequestedEventArgs *>;
    using LayoutRequestedHandler = wf::ITypedEventHandler<CoreTextEditContext *, CoreTextLayoutRequestedEventArgs *>;
    using TextUpdatingHandler = wf::ITypedEventHandler<CoreTextEditContext *, CoreTextTextUpdatingEventArgs *>;
    using SelectionUpdatingHandler = wf::ITypedEventHandler<CoreTextEditContext *, CoreTextSelectionUpdatingEventArgs *>;
    using FormatUpdatingHandler = wf::ITypedEventHandler<CoreTextEditContext *, CoreTextFormatUpdatingEventArgs *>;
    using CompositionStartedHandler = wf::ITypedEventHandler<CoreTextEditContext *, CoreTextCompositionStartedEventArgs *>;
    using CompositionCompletedHandler = wf::ITypedEventHandler<CoreTextEditContext *, CoreTextCompositionCompletedEventArgs *>;
    using EditContextHandler = wf::ITypedEventHandler<CoreTextEditContext *, IInspectable *>;
    using ServicesManagerHandler = wf::ITypedEventHandler<CoreTextServicesManager *, IInspectable *>;
    using SegmentView = wfc::IVectorView<CoreTextCompositionSegment *>;

    struct __declspec(uuid("1f34ebb6-b79f-4121-a5e7-fda9b8616e30")) __declspec(novtable) ICoreTextCompositionCompletedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CompositionSegments(SegmentView **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Value) = 0;
    };

    struct __declspec(uuid("776c6bd9-4ead-4da7-8f47-3a88b523cc34")) __declspec(novtable) ICoreTextCompositionSegment : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PreconversionString(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Range(CoreTextRange *Value) = 0;
    };

    struct __declspec(uuid("276b16a9-64e7-4ab0-bc4b-a02d73835bfb")) __declspec(novtable) ICoreTextCompositionStartedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Value) = 0;
    };

    struct __declspec(uuid("bf6608af-4041-47c3-b263-a918eb5eaef2")) __declspec(novtable) ICoreTextEditContext : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Name(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Name(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InputScope(CoreTextInputScope *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InputScope(CoreTextInputScope Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsReadOnly(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsReadOnly(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InputPaneDisplayPolicy(CoreTextInputPaneDisplayPolicy *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InputPaneDisplayPolicy(CoreTextInputPaneDisplayPolicy Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_TextRequested(TextRequestedHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_TextRequested(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SelectionRequested(SelectionRequestedHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SelectionRequested(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_LayoutRequested(LayoutRequestedHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_LayoutRequested(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_TextUpdating(TextUpdatingHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_TextUpdating(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SelectionUpdating(SelectionUpdatingHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SelectionUpdating(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_FormatUpdating(FormatUpdatingHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_FormatUpdating(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_CompositionStarted(CompositionStartedHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CompositionStarted(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_CompositionCompleted(CompositionCompletedHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CompositionCompleted(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_FocusRemoved(EditContextHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_FocusRemoved(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE NotifyFocusEnter() = 0;
        virtual HRESULT STDMETHODCALLTYPE NotifyFocusLeave() = 0;
        virtual HRESULT STDMETHODCALLTYPE NotifyTextChanged(CoreTextRange ModifiedRange, INT32 NewLength, CoreTextRange NewSelection) = 0;
        virtual HRESULT STDMETHODCALLTYPE NotifySelectionChanged(CoreTextRange Selection) = 0;
        virtual HRESULT STDMETHODCALLTYPE NotifyLayoutChanged() = 0;
    };

    struct __declspec(uuid("b1867dbb-083b-49e1-b281-2b35d62bf466")) __declspec(novtable) ICoreTextEditContext2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_NotifyFocusLeaveCompleted(EditContextHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_NotifyFocusLeaveCompleted(EventRegistrationToken Cookie) = 0;
    };

    struct __declspec(uuid("7310bd33-b4a8-43b1-b37b-0724d4aca7ab")) __declspec(novtable) ICoreTextFormatUpdatingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Range(CoreTextRange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TextColor(wf::IReference<ABI::Windows::UI::ViewManagement::UIElementType> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BackgroundColor(wf::IReference<ABI::Windows::UI::ViewManagement::UIElementType> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UnderlineColor(wf::IReference<ABI::Windows::UI::ViewManagement::UIElementType> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UnderlineType(wf::IReference<ABI::Windows::UI::Text::UnderlineType> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Reason(CoreTextFormatUpdatingReason *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Result(CoreTextFormatUpdatingResult *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Result(CoreTextFormatUpdatingResult Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Value) = 0;
    };

    struct __declspec(uuid("e972c974-4436-4917-80d0-a525e4ca6780")) __declspec(novtable) ICoreTextLayoutBounds : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TextBounds(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TextBounds(wf::Rect Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ControlBounds(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ControlBounds(wf::Rect Value) = 0;
    };

    struct __declspec(uuid("2555a8cc-51fd-4f03-98bf-ac78174d68e0")) __declspec(novtable) ICoreTextLayoutRequest : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Range(CoreTextRange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LayoutBounds(ICoreTextLayoutBounds **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Value) = 0;
    };

    struct __declspec(uuid("676de624-cd3d-4bcd-bf01-7f7110954511")) __declspec(novtable) ICoreTextLayoutRequest2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LayoutBoundsVisualPixels(ICoreTextLayoutBounds **Value) = 0;
    };

    struct __declspec(uuid("b1dc6ae0-9a7b-4e9e-a566-4a6b5f8ad676")) __declspec(novtable) ICoreTextLayoutRequestedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Request(ICoreTextLayoutRequest **Value) = 0;
    };

    struct __declspec(uuid("f0a70403-208b-4301-883c-74ca7485fd8d")) __declspec(novtable) ICoreTextSelectionRequest : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Selection(CoreTextRange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Selection(CoreTextRange Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Value) = 0;
    };

    struct __declspec(uuid("13c6682b-f614-421a-8f4b-9ec8a5a37fcd")) __declspec(novtable) ICoreTextSelectionRequestedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Request(ICoreTextSelectionRequest **Value) = 0;
    };

    struct __declspec(uuid("d445839f-fe7f-4bd5-8a26-0922c1b3e639")) __declspec(novtable) ICoreTextSelectionUpdatingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Selection(CoreTextRange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Result(CoreTextSelectionUpdatingResult *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Result(CoreTextSelectionUpdatingResult Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Value) = 0;
    };

    struct __declspec(uuid("c2507d83-6e0a-4a8a-bdf8-1948874854ba")) __declspec(novtable) ICoreTextServicesManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InputLanguage(wg::ILanguage **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_InputLanguageChanged(ServicesManagerHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_InputLanguageChanged(EventRegistrationToken Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateEditContext(ICoreTextEditContext **Value) = 0;
    };

    struct __declspec(uuid("1520a388-e2cf-4d65-aeb9-b32d86fe39b9")) __declspec(novtable) ICoreTextServicesManagerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(ICoreTextServicesManager **Value) = 0;
    };

    struct __declspec(uuid("91859a46-eccf-47a4-8ae7-098a9c6fbb15")) __declspec(novtable) ICoreTextServicesStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HiddenCharacter(WCHAR *Value) = 0;
    };

    struct __declspec(uuid("50d950a9-f51e-4cc1-8ca1-e6346d1a61be")) __declspec(novtable) ICoreTextTextRequest : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Range(CoreTextRange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Text(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Value) = 0;
    };

    struct __declspec(uuid("f096a2d0-41c6-4c02-8b1a-d953b00cabb3")) __declspec(novtable) ICoreTextTextRequestedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Request(ICoreTextTextRequest **Value) = 0;
    };

    struct __declspec(uuid("eea7918d-cc2b-4f03-8ff6-02fd217db450")) __declspec(novtable) ICoreTextTextUpdatingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Range(CoreTextRange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NewSelection(CoreTextRange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InputLanguage(wg::ILanguage **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Result(CoreTextTextUpdatingResult *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Result(CoreTextTextUpdatingResult Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Value) = 0;
    };
}

namespace ABI::Windows::UI::ViewManagement::Core
{
    using OcclusionView = wfc::IVectorView<CoreInputViewOcclusion *>;
    using OcclusionsChangedHandler = wf::ITypedEventHandler<CoreInputView *, CoreInputViewOcclusionsChangedEventArgs *>;
    using TransferringFocusHandler = wf::ITypedEventHandler<CoreInputView *, CoreInputViewTransferringXYFocusEventArgs *>;
    using InputViewHandler = wf::ITypedEventHandler<CoreInputView *, IInspectable *>;
    using ShowingHandler = wf::ITypedEventHandler<CoreInputView *, CoreInputViewShowingEventArgs *>;
    using HidingHandler = wf::ITypedEventHandler<CoreInputView *, CoreInputViewHidingEventArgs *>;
    using AnimationStartingHandler = wf::ITypedEventHandler<CoreInputView *, CoreInputViewAnimationStartingEventArgs *>;
    using FrameworkAnimationHandler = wf::ITypedEventHandler<CoreFrameworkInputView *, CoreFrameworkInputViewAnimationStartingEventArgs *>;
    using FrameworkOcclusionsHandler = wf::ITypedEventHandler<CoreFrameworkInputView *, CoreFrameworkInputViewOcclusionsChangedEventArgs *>;

    struct __declspec(uuid("c770cd7a-7001-4c32-bf94-25c1f554cbf1")) __declspec(novtable) ICoreInputView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_OcclusionsChanged(OcclusionsChangedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_OcclusionsChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCoreInputViewOcclusions(OcclusionView **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryShowPrimaryView(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryHidePrimaryView(boolean *Result) = 0;
    };

    struct __declspec(uuid("0ed726c1-e09a-4ae8-aedf-dfa4857d1a01")) __declspec(novtable) ICoreInputView2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_XYFocusTransferringFromPrimaryView(TransferringFocusHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_XYFocusTransferringFromPrimaryView(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_XYFocusTransferredToPrimaryView(InputViewHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_XYFocusTransferredToPrimaryView(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryTransferXYFocusToPrimaryView(wf::Rect Origin, CoreInputViewXYFocusTransferDirection Direction,
                                                                          boolean *Result) = 0;
    };

    struct __declspec(uuid("bc941653-3ab9-4849-8f58-46e7f0353cfc")) __declspec(novtable) ICoreInputView3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE TryShow(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryShowWithKind(CoreInputViewKind Type, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryHide(boolean *Result) = 0;
    };

    struct __declspec(uuid("002863d6-d9ef-57eb-8cef-77f6ce1b7ee7")) __declspec(novtable) ICoreInputView4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_PrimaryViewShowing(ShowingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PrimaryViewShowing(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PrimaryViewHiding(HidingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PrimaryViewHiding(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("136316e0-c6d5-5c57-811e-1ad8a99ba6ab")) __declspec(novtable) ICoreInputView5 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE IsKindSupported(CoreInputViewKind Type, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SupportedKindsChanged(InputViewHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SupportedKindsChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PrimaryViewAnimationStarting(AnimationStartingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PrimaryViewAnimationStarting(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("7d9b97cd-edbe-49cf-a54f-337de052907f")) __declspec(novtable) ICoreInputViewStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(ICoreInputView **Result) = 0;
    };

    struct __declspec(uuid("7ebc0862-d049-4e52-87b0-1e90e98c49ed")) __declspec(novtable) ICoreInputViewStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForUIContext(ABI::Windows::UI::IUIContext *Context, ICoreInputView **Result) = 0;
    };

    struct __declspec(uuid("d77c94ae-46b8-5d4a-9489-8ddec3d639a6")) __declspec(novtable) ICoreFrameworkInputView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_PrimaryViewAnimationStarting(FrameworkAnimationHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PrimaryViewAnimationStarting(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_OcclusionsChanged(FrameworkOcclusionsHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_OcclusionsChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("6eebd9b6-eac2-5f8b-975f-772ee3e42eeb")) __declspec(novtable) ICoreFrameworkInputViewStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForUIContext(ABI::Windows::UI::IUIContext *Context, ICoreFrameworkInputView **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(ICoreFrameworkInputView **Result) = 0;
    };
}

/* Framework side of CoreInputView that XAML subscribes to; the handler is a private TypedEventHandler */
struct __declspec(novtable) ICtiFrameworkOcclusionsHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(wuvc::ICoreInputView *Sender, IInspectable *Args) = 0;
};

struct __declspec(uuid("eef2539f-738f-4b44-89f2-128c9978fa52")) __declspec(novtable) ICtiFrameworkInputView : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE add_FrameworkOcclusionsChanged(ICtiFrameworkOcclusionsHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameworkOcclusionsChanged(EventRegistrationToken Token) = 0;
};

/* Status codes the edit context reports back to the input engine */
constexpr HRESULT CTI_E_NO_LISTENER = static_cast<HRESULT>(0x80403301);
constexpr HRESULT CTI_E_REJECTED = static_cast<HRESULT>(0x87B21401);
constexpr HRESULT CTI_E_DEFERRED = static_cast<HRESULT>(0x87B21404);

/* What an input method asks the app to draw over a run of text */
struct CTI_TEXT_FORMAT
{
    BOOLEAN HasTextColor;
    ABI::Windows::UI::ViewManagement::UIElementType TextColor;
    wutc::CoreTextFormatUpdatingReason Reason;
    BOOLEAN HasBackgroundColor;
    ABI::Windows::UI::ViewManagement::UIElementType BackgroundColor;
    BOOLEAN HasUnderlineColor;
    ABI::Windows::UI::ViewManagement::UIElementType UnderlineColor;
    BOOLEAN HasUnderlineType;
    ABI::Windows::UI::Text::UnderlineType UnderlineType;
};

/* A finished composition run, for CompositionCompleted */
struct CTI_SEGMENT
{
    rt::String Preconversion;
    wutc::CoreTextRange Range;
};

class CtiServicesManager;
class CtiEditContext;

/* The calling thread's text services manager, made on first use */
HRESULT
CtiGetThreadManager(
    _Out_ rt::ComPtr<CtiServicesManager> &Manager);

/* Language object for a BCP 47 tag */
HRESULT
CtiLanguageForTag(
    _In_ HSTRING Tag,
    _Outptr_ wg::ILanguage **Language);

/* A Windows.Foundation.Deferral that runs Completed once */
HRESULT
CtiCreateDeferral(
    _In_ std::function<void()> Completed,
    _Outptr_ wf::IDeferral **Deferral);

/* The window of the calling thread's CoreWindow, or NULL when the thread has none */
HWND
CtiThreadCoreWindow(VOID);

/* Ordinal 1500: a producer for a text input consumer, returned as its ITextInputProducer */
HRESULT
CtiCreateTextInputProducer(
    _In_ IUnknown *Consumer,
    _Outptr_ IUnknown **Producer);

/* Ordinal 1501 */
HRESULT
CtiCreateTextInputProducerSite(
    _In_ BOOLEAN ForComponent,
    _Outptr_ IUnknown **Site);

/* Ordinal 1502 */
HRESULT
CtiCreateInputMethodContext(
    _In_ ULONG Id,
    _In_opt_ VOID *KeyboardControl,
    _Outptr_result_maybenull_ IUnknown **Context);

/* TRUE when a producer serves the window and so takes its key messages */
BOOLEAN
CtiWindowHasProducer(
    _In_ HWND Window);

/* TRUE when the calling thread has a producer, which then stands in for the text input host */
BOOLEAN
CtiThreadProducerFocus(
    _Out_ BOOLEAN *HasFocus);

/* Asks the touch keyboard host to show or hide the keyboard */
VOID
CtiPublishKeyboardRequest(
    _In_ BOOLEAN Show,
    _In_ wuvc::CoreInputViewKind Kind);

/* Whether the process holds a capability; processes outside an app container hold them all */
BOOLEAN
CtiCapabilityCheck(
    _In_ PCWSTR Capability);

/* Text services manager, one per thread */
class CtiServicesManager final : public rt::Object<CtiServicesManager, wutc::ICoreTextServicesManager>
{
public:
    static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextServicesManager"; }

    bool Agile() const noexcept { return false; }

    STDMETHODIMP get_InputLanguage(_Outptr_ wg::ILanguage **Value) override;
    STDMETHODIMP add_InputLanguageChanged(_In_ wutc::ServicesManagerHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_InputLanguageChanged(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP CreateEditContext(_Outptr_ wutc::ICoreTextEditContext **Value) override;

    /* Keyboard layout change for the thread; raises InputLanguageChanged when the language differs */
    HRESULT
    UpdateInputLanguage(
        _In_ LANGID Language);

    /* Current language tag as last set, empty until the first layout change */
    HRESULT
    CopyInputLanguageTag(
        _Out_ rt::String &Tag);

    /* Input engine: focus bookkeeping for the thread's edit contexts */
    HRESULT
    EnterFocus(
        _In_ CtiEditContext *Context);

    VOID
    LeaveFocus(
        _In_ CtiEditContext *Context);

    VOID
    OnSelectionChanged(
        _In_ CtiEditContext *Context,
        _In_ wutc::CoreTextRange Selection);

    VOID
    OnLayoutChanged(
        _In_ CtiEditContext *Context);

    VOID
    OnScopeChanged(
        _In_ CtiEditContext *Context);

    /* Window procedure hook of the CoreWindow while an edit context has focus */
    LRESULT
    HandleMessage(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam,
        _Out_ BOOL *Handled);

    /* A producer subclassed the window; its hook calls HandleMessage in place of the manager's own */
    VOID
    AdoptProducerWindow(
        _In_ HWND Window);

    VOID
    ReleaseProducerWindow(
        _In_ HWND Window);

    HWND HookedWindow() const noexcept { return m_Window; }

private:
    HRESULT SetCurrentInputLanguage(_In_ std::wstring_view Tag);
    VOID HookWindow(_In_ HWND Window);
    VOID UnhookWindow();
    VOID ApplyImeState();
    VOID RestoreImeState();
    VOID InsertCharacters(_In_ std::wstring_view Text);
    VOID OnStartComposition();
    VOID OnComposition(_In_ LPARAM Flags);
    VOID OnEndComposition();
    VOID ReportCompositionFormat(_In_ HIMC Context, _In_ INT32 Start, _In_ std::wstring_view Text);
    VOID PlaceImeWindows();
    VOID CompleteComposition();

    std::mutex m_Lock;
    rt::String m_InputLanguage;
    rt::EventSource<wutc::ServicesManagerHandler> m_InputLanguageChanged{ rt::EventWrap::Direct };

    /* Input engine state, touched only on the manager's thread */
    CtiEditContext *m_Focused = nullptr;
    HWND m_Window = nullptr;
    HIMC m_SavedIme = nullptr;
    BOOLEAN m_ImeDetached = FALSE;
    BOOLEAN m_ViaProducer = FALSE;
    BOOLEAN m_Composing = FALSE;
    INT32 m_CompositionStart = 0;
    INT32 m_CompositionEnd = 0;
    WCHAR m_PendingHigh = 0;
    std::vector<CTI_SEGMENT> m_Segments;
};

/* CoreTextEditContext */
class CtiEditContext final : public rt::Object<CtiEditContext, wutc::ICoreTextEditContext, wutc::ICoreTextEditContext2>
{
public:
    static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextEditContext"; }

    bool Agile() const noexcept { return false; }

    explicit CtiEditContext(
        _In_ CtiServicesManager *Manager) noexcept;
    ~CtiEditContext();

    STDMETHODIMP get_Name(_Out_ HSTRING *Value) override;
    STDMETHODIMP put_Name(_In_opt_ HSTRING Value) override;
    STDMETHODIMP get_InputScope(_Out_ wutc::CoreTextInputScope *Value) override;
    STDMETHODIMP put_InputScope(_In_ wutc::CoreTextInputScope Value) override;
    STDMETHODIMP get_IsReadOnly(_Out_ boolean *Value) override;
    STDMETHODIMP put_IsReadOnly(_In_ boolean Value) override;
    STDMETHODIMP get_InputPaneDisplayPolicy(_Out_ wutc::CoreTextInputPaneDisplayPolicy *Value) override;
    STDMETHODIMP put_InputPaneDisplayPolicy(_In_ wutc::CoreTextInputPaneDisplayPolicy Value) override;
    STDMETHODIMP add_TextRequested(_In_ wutc::TextRequestedHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_TextRequested(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP add_SelectionRequested(_In_ wutc::SelectionRequestedHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_SelectionRequested(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP add_LayoutRequested(_In_ wutc::LayoutRequestedHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_LayoutRequested(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP add_TextUpdating(_In_ wutc::TextUpdatingHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_TextUpdating(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP add_SelectionUpdating(_In_ wutc::SelectionUpdatingHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_SelectionUpdating(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP add_FormatUpdating(_In_ wutc::FormatUpdatingHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_FormatUpdating(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP add_CompositionStarted(_In_ wutc::CompositionStartedHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_CompositionStarted(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP add_CompositionCompleted(_In_ wutc::CompositionCompletedHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_CompositionCompleted(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP add_FocusRemoved(_In_ wutc::EditContextHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_FocusRemoved(_In_ EventRegistrationToken Cookie) override;
    STDMETHODIMP NotifyFocusEnter() override;
    STDMETHODIMP NotifyFocusLeave() override;
    STDMETHODIMP NotifyTextChanged(_In_ wutc::CoreTextRange ModifiedRange, _In_ INT32 NewLength, _In_ wutc::CoreTextRange NewSelection) override;
    STDMETHODIMP NotifySelectionChanged(_In_ wutc::CoreTextRange Selection) override;
    STDMETHODIMP NotifyLayoutChanged() override;
    STDMETHODIMP add_NotifyFocusLeaveCompleted(_In_ wutc::EditContextHandler *Handler, _Out_ EventRegistrationToken *Cookie) override;
    STDMETHODIMP remove_NotifyFocusLeaveCompleted(_In_ EventRegistrationToken Cookie) override;

    /* Calls the input engine makes into the app */
    HRESULT GetSelection(_Out_ wutc::CoreTextRange *Selection);
    HRESULT QueryText(_In_ wutc::CoreTextRange Range, _Out_ rt::String &Text);
    HRESULT ReplaceText(_In_ wutc::CoreTextRange Range, _In_ std::wstring_view Text, _In_opt_ const wutc::CoreTextRange *NewSelection);
    HRESULT SetSelection(_In_ wutc::CoreTextRange Selection);
    HRESULT SetTextFormat(_In_ wutc::CoreTextRange Range, _In_ const CTI_TEXT_FORMAT &Format);
    HRESULT GetLayoutBounds(_In_ wutc::CoreTextRange Range, _Out_ wf::Rect *TextBounds, _Out_ wf::Rect *ControlBounds, _Out_ BOOLEAN *VisualPixels);
    HRESULT SetInComposition(_In_ BOOLEAN Composing, _In_ std::vector<CTI_SEGMENT> &&Segments);
    HRESULT ForceRemoveFocus();
    HRESULT FocusLeaveCompleted();

    BOOLEAN Focused() const noexcept { return m_Focused; }
    BOOLEAN ReadOnly() const noexcept { return m_ReadOnly; }
    wutc::CoreTextInputScope InputScope() const noexcept { return m_InputScope; }
    wutc::ICoreTextEditContext *Sender() noexcept { return static_cast<wutc::ICoreTextEditContext *>(this); }

    /* Requests made before focus moves on report themselves canceled */
    ULONG Generation() const noexcept { return m_Generation.load(); }

private:
    rt::ComPtr<CtiServicesManager> m_Manager;
    std::atomic<ULONG> m_Generation{ 0 };
    rt::String m_Name;
    wutc::CoreTextInputScope m_InputScope = wutc::CoreTextInputScope_Default;
    wutc::CoreTextInputPaneDisplayPolicy m_DisplayPolicy = wutc::CoreTextInputPaneDisplayPolicy_Automatic;
    BOOLEAN m_ReadOnly = FALSE;
    BOOLEAN m_Focused = FALSE;

    rt::EventSource<wutc::TextRequestedHandler> m_TextRequested{ rt::EventWrap::Direct };
    rt::EventSource<wutc::SelectionRequestedHandler> m_SelectionRequested{ rt::EventWrap::Direct };
    rt::EventSource<wutc::LayoutRequestedHandler> m_LayoutRequested{ rt::EventWrap::Direct };
    rt::EventSource<wutc::TextUpdatingHandler> m_TextUpdating{ rt::EventWrap::Direct };
    rt::EventSource<wutc::SelectionUpdatingHandler> m_SelectionUpdating{ rt::EventWrap::Direct };
    rt::EventSource<wutc::FormatUpdatingHandler> m_FormatUpdating{ rt::EventWrap::Direct };
    rt::EventSource<wutc::CompositionStartedHandler> m_CompositionStarted{ rt::EventWrap::Direct };
    rt::EventSource<wutc::CompositionCompletedHandler> m_CompositionCompleted{ rt::EventWrap::Direct };
    rt::EventSource<wutc::EditContextHandler> m_FocusRemoved{ rt::EventWrap::Direct };
    rt::EventSource<wutc::EditContextHandler> m_FocusLeaveCompleted{ rt::EventWrap::Direct };
};

/* Factories, one per activatable class */
HRESULT CtiCreateServicesManagerFactory(IActivationFactory **Factory) noexcept;
HRESULT CtiCreateServicesConstantsFactory(IActivationFactory **Factory) noexcept;
HRESULT CtiCreateInputViewFactory(IActivationFactory **Factory) noexcept;
HRESULT CtiCreateFrameworkInputViewFactory(IActivationFactory **Factory) noexcept;
HRESULT CtiCreateTextFormatFactory(IActivationFactory **Factory) noexcept;
HRESULT CtiCreateTextInputServiceFactory(IActivationFactory **Factory) noexcept;
