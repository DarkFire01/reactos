/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The keyboard view as CoreInputView sees it: occlusions, visibility and supported kinds
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "textinput.hpp"

namespace ABI::Windows::UI::ViewManagement::Core
{
    struct __declspec(uuid("cc36ce06-3865-4177-b5f5-8b65e0b9ce84")) __declspec(novtable) ICoreInputViewOcclusion : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_OccludingRect(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_OcclusionKind(CoreInputViewOcclusionKind *Value) = 0;
    };

    struct __declspec(uuid("be1027e8-b3ee-4df7-9554-89cdc66082c2")) __declspec(novtable) ICoreInputViewOcclusionsChangedEventArgs
        : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Occlusions(OcclusionView **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
    };

    struct __declspec(uuid("ca52261b-fb9e-5daf-a98c-262b8b76af50")) __declspec(novtable) ICoreInputViewShowingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE TryCancel(boolean *Result) = 0;
    };

    struct __declspec(uuid("eada47bd-bac5-5336-848d-41083584daad")) __declspec(novtable) ICoreInputViewHidingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE TryCancel(boolean *Result) = 0;
    };
}

namespace ABI::Windows::Foundation::Collections
{
    template <>
    struct __declspec(uuid("5bb57354-4f40-5ef3-a5d1-6a6049f905a1")) __declspec(novtable) IIterator<wuvc::CoreInputViewOcclusion *>
        : IIterator_impl<ABI::Windows::Foundation::Internal::AggregateType<wuvc::CoreInputViewOcclusion *, wuvc::ICoreInputViewOcclusion *>>
    {
    };

    template <>
    struct __declspec(uuid("0a11958b-63da-5566-913a-180550dad26a")) __declspec(novtable) IIterable<wuvc::CoreInputViewOcclusion *>
        : IIterable_impl<ABI::Windows::Foundation::Internal::AggregateType<wuvc::CoreInputViewOcclusion *, wuvc::ICoreInputViewOcclusion *>>
    {
    };
}

/* What changed with a keyboard view update, handed to the views of each thread */
struct CTI_KEYBOARD_CHANGE
{
    BOOLEAN Showing;
    BOOLEAN Hiding;
    BOOLEAN OcclusionsChanged;
    BOOLEAN KindsChanged;
};

/* Starts watching the keyboard view for the views of the calling thread */
VOID
CtiWatchKeyboardView(VOID);

/* The occlusions of the keyboard view, relative to the client area of Window in DIPs; NULL while nothing occludes */
HRESULT
CtiKeyboardOcclusions(
    _In_opt_ HWND Window,
    _Outptr_result_maybenull_ wuvc::OcclusionView **Result);

/* Whether the running keyboard host offers the kind */
BOOLEAN
CtiKeyboardKindSupported(
    _In_ wuvc::CoreInputViewKind Kind);

HRESULT
CtiCreateOcclusionsChangedArgs(
    _In_opt_ wuvc::OcclusionView *Occlusions,
    _Outptr_ wuvc::ICoreInputViewOcclusionsChangedEventArgs **Args);

HRESULT
CtiCreateShowingArgs(
    _Outptr_ wuvc::ICoreInputViewShowingEventArgs **Args);

HRESULT
CtiCreateHidingArgs(
    _Outptr_ wuvc::ICoreInputViewHidingEventArgs **Args);

/* Implemented by the input views; runs on the thread that owns them */
VOID
CtiDispatchKeyboardChange(
    _In_ const CTI_KEYBOARD_CHANGE &Change);
