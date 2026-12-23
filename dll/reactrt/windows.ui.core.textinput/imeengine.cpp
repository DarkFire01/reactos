/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Input engine feeding typed characters and IMM compositions to the focused edit context
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "textinput.hpp"

#include <commctrl.h>

namespace
{
    namespace wut = ABI::Windows::UI::Text;
    namespace wuv = ABI::Windows::UI::ViewManagement;

    constexpr UINT_PTR CtiSubclassId = 0x54495450;

    /* Posted to the hooked window so NotifyFocusLeaveCompleted arrives after NotifyFocusLeave returns */
    UINT
    CtiFocusLeaveMessage()
    {
        static const UINT Message = RegisterWindowMessageW(L"ReactOS.TextInput.FocusLeaveCompleted");
        return Message;
    }

    LRESULT
    CALLBACK
    CtiSubclassProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam,
        _In_ UINT_PTR Id,
        _In_ DWORD_PTR Data)
    {
        BOOL Handled = FALSE;

        UNREFERENCED_PARAMETER(Id);

        const LRESULT Result = reinterpret_cast<CtiServicesManager *>(Data)->HandleMessage(Window, Message, WParam, LParam, &Handled);
        if (Handled)
            return Result;
        return DefSubclassProc(Window, Message, WParam, LParam);
    }

    BOOLEAN
    CtiScopeBlocksIme(
        _In_ wutc::CoreTextInputScope Scope)
    {
        switch (Scope)
        {
            case wutc::CoreTextInputScope_Password:
            case wutc::CoreTextInputScope_PasswordNumeric:
            case wutc::CoreTextInputScope_PinNumeric:
            case wutc::CoreTextInputScope_PinAlphanumeric:
                return TRUE;
            default:
                return FALSE;
        }
    }

    /* A composition string of the context, empty when the IME has none */
    std::wstring
    CtiReadCompositionString(
        _In_ HIMC Context,
        _In_ DWORD Index)
    {
        std::wstring Text;
        const LONG Bytes = ImmGetCompositionStringW(Context, Index, nullptr, 0);

        if (Bytes <= 0)
            return Text;
        try
        {
            Text.resize(Bytes / sizeof(WCHAR));
        }
        catch (...)
        {
            return std::wstring();
        }
        ImmGetCompositionStringW(Context, Index, Text.data(), Bytes);
        return Text;
    }

    /* How each IMM clause attribute is drawn */
    VOID
    CtiFormatForAttribute(
        _In_ BYTE Attribute,
        _Out_ CTI_TEXT_FORMAT *Format)
    {
        *Format = {};
        Format->HasUnderlineType = TRUE;

        switch (Attribute)
        {
            case ATTR_TARGET_CONVERTED:
                Format->Reason = wutc::CoreTextFormatUpdatingReason_CompositionTargetConverted;
                Format->UnderlineType = wut::UnderlineType_Thick;
                break;
            case ATTR_CONVERTED:
                Format->Reason = wutc::CoreTextFormatUpdatingReason_CompositionConverted;
                Format->UnderlineType = wut::UnderlineType_Single;
                break;
            case ATTR_TARGET_NOTCONVERTED:
                Format->Reason = wutc::CoreTextFormatUpdatingReason_CompositionTargetUnconverted;
                Format->UnderlineType = wut::UnderlineType_Single;
                Format->HasBackgroundColor = TRUE;
                Format->BackgroundColor = wuv::UIElementType_Highlight;
                Format->HasTextColor = TRUE;
                Format->TextColor = wuv::UIElementType_HighlightText;
                break;
            case ATTR_INPUT_ERROR:
                Format->Reason = wutc::CoreTextFormatUpdatingReason_CompositionUnconverted;
                Format->UnderlineType = wut::UnderlineType_Wave;
                break;
            case ATTR_FIXEDCONVERTED:
                Format->Reason = wutc::CoreTextFormatUpdatingReason_CompositionConverted;
                Format->UnderlineType = wut::UnderlineType_None;
                break;
            case ATTR_INPUT:
            default:
                Format->Reason = wutc::CoreTextFormatUpdatingReason_CompositionUnconverted;
                Format->UnderlineType = wut::UnderlineType_Dotted;
                break;
        }
    }
}

/* Takes focus for Context; whoever held it is told to let go */
HRESULT
CtiServicesManager::EnterFocus(
    _In_ CtiEditContext *Context)
{
    rt::String Tag;

    if (m_Focused && m_Focused != Context)
    {
        rt::ComPtr<CtiEditContext> Previous(m_Focused);

        CompleteComposition();
        Previous->ForceRemoveFocus();
        if (m_Focused == Previous.Get())
        {
            RestoreImeState();
            m_Focused = nullptr;
        }
    }

    m_Focused = Context;
    m_PendingHigh = 0;

    HWND Window = CtiThreadCoreWindow();
    if (!Window)
        Window = GetFocus();
    if (Window)
        HookWindow(Window);

    CopyInputLanguageTag(Tag);
    if (Tag.Empty())
        UpdateInputLanguage(LOWORD(HandleToUlong(GetKeyboardLayout(0))));

    ApplyImeState();
    return S_OK;
}

VOID
CtiServicesManager::LeaveFocus(
    _In_ CtiEditContext *Context)
{
    if (m_Focused != Context)
        return;

    CompleteComposition();
    RestoreImeState();
    m_Focused = nullptr;
    m_PendingHigh = 0;

    Context->AddRef();
    if (!m_Window || !PostMessageW(m_Window, CtiFocusLeaveMessage(), 0, reinterpret_cast<LPARAM>(Context)))
    {
        Context->FocusLeaveCompleted();
        Context->Release();
    }
}

VOID
CtiServicesManager::OnSelectionChanged(
    _In_ CtiEditContext *Context,
    _In_ wutc::CoreTextRange Selection)
{
    if (m_Focused != Context || !m_Composing)
        return;

    /* Moving the caret out of the composition ends it, as with any IME host */
    if (Selection.StartCaretPosition < m_CompositionStart || Selection.EndCaretPosition > m_CompositionEnd)
        CompleteComposition();
}

VOID
CtiServicesManager::OnLayoutChanged(
    _In_ CtiEditContext *Context)
{
    if (m_Focused == Context)
        PlaceImeWindows();
}

VOID
CtiServicesManager::OnScopeChanged(
    _In_ CtiEditContext *Context)
{
    if (m_Focused != Context)
        return;
    if (Context->ReadOnly() || CtiScopeBlocksIme(Context->InputScope()))
        CompleteComposition();
    ApplyImeState();
}

LRESULT
CtiServicesManager::HandleMessage(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam,
    _Out_ BOOL *Handled)
{
    *Handled = FALSE;

    if (Message == CtiFocusLeaveMessage() && Message != 0)
    {
        CtiEditContext *Left = reinterpret_cast<CtiEditContext *>(LParam);

        Left->FocusLeaveCompleted();
        Left->Release();
        *Handled = TRUE;
        return 0;
    }

    switch (Message)
    {
        case WM_CHAR:
        {
            const WCHAR Character = static_cast<WCHAR>(WParam);

            if (!m_Focused || m_Focused->ReadOnly())
                break;

            if (IS_HIGH_SURROGATE(Character))
            {
                m_PendingHigh = Character;
                *Handled = TRUE;
                return 0;
            }
            if (IS_LOW_SURROGATE(Character))
            {
                if (m_PendingHigh)
                {
                    const WCHAR Pair[2] = { m_PendingHigh, Character };
                    m_PendingHigh = 0;
                    InsertCharacters(std::wstring_view(Pair, 2));
                }
                *Handled = TRUE;
                return 0;
            }

            /* Control characters stay key input for the app */
            m_PendingHigh = 0;
            if (Character < L' ' || Character == 0x7F)
                break;

            InsertCharacters(std::wstring_view(&Character, 1));
            *Handled = TRUE;
            return 0;
        }

        case WM_IME_SETCONTEXT:
            if (m_Focused && WParam)
            {
                *Handled = TRUE;
                return DefSubclassProc(Window, Message, WParam, LParam & ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW));
            }
            break;

        case WM_IME_STARTCOMPOSITION:
            if (!m_Focused)
                break;
            OnStartComposition();
            *Handled = TRUE;
            return 0;

        case WM_IME_COMPOSITION:
            if (!m_Focused)
                break;
            OnComposition(LParam);
            *Handled = TRUE;
            return 0;

        case WM_IME_ENDCOMPOSITION:
            if (!m_Focused)
                break;
            OnEndComposition();
            *Handled = TRUE;
            return 0;

        case WM_INPUTLANGCHANGE:
            UpdateInputLanguage(LOWORD(LParam));
            break;

        case WM_NCDESTROY:
            UnhookWindow();
            break;

        default:
            break;
    }
    return 0;
}

VOID
CtiServicesManager::HookWindow(
    _In_ HWND Window)
{
    if (m_Window == Window)
        return;

    UnhookWindow();

    /* A producer already sees every message of its window and passes them on to us */
    if (CtiWindowHasProducer(Window))
    {
        m_Window = Window;
        m_ViaProducer = TRUE;
        return;
    }
    if (SetWindowSubclass(Window, CtiSubclassProc, CtiSubclassId, reinterpret_cast<DWORD_PTR>(this)))
        m_Window = Window;
}

VOID
CtiServicesManager::UnhookWindow()
{
    if (!m_Window)
        return;

    RestoreImeState();
    if (!m_ViaProducer)
        RemoveWindowSubclass(m_Window, CtiSubclassProc, CtiSubclassId);
    m_ViaProducer = FALSE;
    m_Window = nullptr;
    m_Composing = FALSE;
}

VOID
CtiServicesManager::AdoptProducerWindow(
    _In_ HWND Window)
{
    if (m_Window != Window || m_ViaProducer)
        return;

    RemoveWindowSubclass(Window, CtiSubclassProc, CtiSubclassId);
    m_ViaProducer = TRUE;
}

/* The producer left a window the engine still serves, so the engine's own hook goes back on */
VOID
CtiServicesManager::ReleaseProducerWindow(
    _In_ HWND Window)
{
    if (m_Window != Window || !m_ViaProducer)
        return;

    m_ViaProducer = FALSE;
    if (!SetWindowSubclass(Window, CtiSubclassProc, CtiSubclassId, reinterpret_cast<DWORD_PTR>(this)))
    {
        RestoreImeState();
        m_Window = nullptr;
        m_Composing = FALSE;
    }
}

/* Password and read only fields take no IME, so the window loses its input context while they have focus */
VOID
CtiServicesManager::ApplyImeState()
{
    if (!m_Window || !m_Focused)
        return;

    if (m_Focused->ReadOnly() || CtiScopeBlocksIme(m_Focused->InputScope()))
    {
        if (!m_ImeDetached)
        {
            m_SavedIme = ImmAssociateContext(m_Window, nullptr);
            m_ImeDetached = TRUE;
        }
    }
    else
    {
        RestoreImeState();
    }
}

VOID
CtiServicesManager::RestoreImeState()
{
    if (!m_ImeDetached)
        return;

    if (m_Window)
        ImmAssociateContext(m_Window, m_SavedIme);
    m_SavedIme = nullptr;
    m_ImeDetached = FALSE;
}

/* Typed text replaces the selection and leaves the caret after it */
VOID
CtiServicesManager::InsertCharacters(
    _In_ std::wstring_view Text)
{
    rt::ComPtr<CtiEditContext> Context(m_Focused);
    wutc::CoreTextRange Selection{};

    if (FAILED(Context->GetSelection(&Selection)))
        return;
    Context->ReplaceText(Selection, Text, nullptr);
}

VOID
CtiServicesManager::OnStartComposition()
{
    rt::ComPtr<CtiEditContext> Context(m_Focused);
    wutc::CoreTextRange Selection{};

    if (m_Composing)
        return;

    if (FAILED(Context->GetSelection(&Selection)))
        Selection = {};

    m_CompositionStart = Selection.StartCaretPosition;
    m_CompositionEnd = Selection.EndCaretPosition;
    m_Composing = TRUE;
    m_Segments.clear();

    Context->SetInComposition(TRUE, std::vector<CTI_SEGMENT>());
    PlaceImeWindows();
}

VOID
CtiServicesManager::OnComposition(
    _In_ LPARAM Flags)
{
    rt::ComPtr<CtiEditContext> Context(m_Focused);

    if (!m_Composing)
        OnStartComposition();
    if (!m_Window || m_Focused != Context.Get())
        return;

    HIMC Ime = ImmGetContext(m_Window);
    if (!Ime)
        return;

    if (Flags & GCS_RESULTSTR)
    {
        const std::wstring Result = CtiReadCompositionString(Ime, GCS_RESULTSTR);
        const std::wstring Reading = CtiReadCompositionString(Ime, GCS_RESULTREADSTR);
        const wutc::CoreTextRange Range = { m_CompositionStart, m_CompositionEnd };
        const INT32 End = m_CompositionStart + static_cast<INT32>(Result.size());

        Context->ReplaceText(Range, Result, nullptr);

        try
        {
            CTI_SEGMENT Segment;
            if (SUCCEEDED(Segment.Preconversion.Set(Reading.empty() ? Result : Reading)))
            {
                Segment.Range = { m_CompositionStart, End };
                m_Segments.push_back(std::move(Segment));
            }
        }
        catch (...)
        {
        }

        m_CompositionStart = End;
        m_CompositionEnd = End;
    }

    if (Flags & GCS_COMPSTR)
    {
        const std::wstring Composition = CtiReadCompositionString(Ime, GCS_COMPSTR);
        const wutc::CoreTextRange Range = { m_CompositionStart, m_CompositionEnd };
        LONG Cursor = static_cast<LONG>(Composition.size());

        if (Flags & GCS_CURSORPOS)
        {
            Cursor = ImmGetCompositionStringW(Ime, GCS_CURSORPOS, nullptr, 0);
            if (Cursor < 0 || Cursor > static_cast<LONG>(Composition.size()))
                Cursor = static_cast<LONG>(Composition.size());
        }

        const wutc::CoreTextRange Caret = { m_CompositionStart + Cursor, m_CompositionStart + Cursor };
        Context->ReplaceText(Range, Composition, &Caret);
        m_CompositionEnd = m_CompositionStart + static_cast<INT32>(Composition.size());

        if (Flags & GCS_COMPATTR)
            ReportCompositionFormat(Ime, m_CompositionStart, Composition);
    }
    else if (Flags & GCS_CURSORPOS)
    {
        const LONG Cursor = ImmGetCompositionStringW(Ime, GCS_CURSORPOS, nullptr, 0);
        if (Cursor >= 0 && m_CompositionStart + Cursor <= m_CompositionEnd)
            Context->SetSelection({ m_CompositionStart + Cursor, m_CompositionStart + Cursor });
    }
    else if (!(Flags & GCS_RESULTSTR) && m_CompositionEnd > m_CompositionStart)
    {
        /* A composition message without strings clears what the IME was composing */
        Context->ReplaceText({ m_CompositionStart, m_CompositionEnd }, std::wstring_view(), nullptr);
        m_CompositionEnd = m_CompositionStart;
    }

    ImmReleaseContext(m_Window, Ime);
    PlaceImeWindows();
}

VOID
CtiServicesManager::OnEndComposition()
{
    rt::ComPtr<CtiEditContext> Context(m_Focused);

    if (!m_Composing)
        return;

    /* Text still in composition when the IME gives up is taken back out */
    if (m_CompositionEnd > m_CompositionStart)
        Context->ReplaceText({ m_CompositionStart, m_CompositionEnd }, std::wstring_view(), nullptr);

    m_Composing = FALSE;
    m_CompositionEnd = m_CompositionStart;
    Context->SetInComposition(FALSE, std::move(m_Segments));
    m_Segments.clear();
}

/* One FormatUpdating per run of equal clause attributes */
VOID
CtiServicesManager::ReportCompositionFormat(
    _In_ HIMC Context,
    _In_ INT32 Start,
    _In_ std::wstring_view Text)
{
    std::vector<BYTE> Attributes;
    const LONG Bytes = ImmGetCompositionStringW(Context, GCS_COMPATTR, nullptr, 0);

    if (Bytes <= 0)
        return;
    try
    {
        Attributes.resize(Bytes);
    }
    catch (...)
    {
        return;
    }
    ImmGetCompositionStringW(Context, GCS_COMPATTR, Attributes.data(), Bytes);

    const size_t Count = std::min(Attributes.size(), Text.size());
    size_t RunStart = 0;
    while (RunStart < Count && m_Focused)
    {
        size_t RunEnd = RunStart + 1;
        CTI_TEXT_FORMAT Format;

        while (RunEnd < Count && Attributes[RunEnd] == Attributes[RunStart])
            RunEnd++;

        CtiFormatForAttribute(Attributes[RunStart], &Format);
        m_Focused->SetTextFormat({ Start + static_cast<INT32>(RunStart), Start + static_cast<INT32>(RunEnd) }, Format);
        RunStart = RunEnd;
    }
}

/* Puts the IME composition and candidate windows at the composed text the app reports */
VOID
CtiServicesManager::PlaceImeWindows()
{
    wf::Rect TextBounds;
    wf::Rect ControlBounds;
    BOOLEAN VisualPixels;

    if (!m_Focused || !m_Composing || !m_Window)
        return;

    const wutc::CoreTextRange Range = { m_CompositionStart, m_CompositionEnd };
    if (FAILED(m_Focused->GetLayoutBounds(Range, &TextBounds, &ControlBounds, &VisualPixels)))
        return;

    FLOAT Scale = 1.0f;
    if (!VisualPixels)
    {
        HDC Screen = GetDC(m_Window);
        if (Screen)
        {
            Scale = GetDeviceCaps(Screen, LOGPIXELSY) / 96.0f;
            ReleaseDC(m_Window, Screen);
        }
    }

    RECT Area;
    Area.left = static_cast<LONG>(TextBounds.X * Scale);
    Area.top = static_cast<LONG>(TextBounds.Y * Scale);
    Area.right = static_cast<LONG>((TextBounds.X + TextBounds.Width) * Scale);
    Area.bottom = static_cast<LONG>((TextBounds.Y + TextBounds.Height) * Scale);
    MapWindowPoints(HWND_DESKTOP, m_Window, reinterpret_cast<LPPOINT>(&Area), 2);

    HIMC Ime = ImmGetContext(m_Window);
    if (!Ime)
        return;

    COMPOSITIONFORM Composition = {};
    Composition.dwStyle = CFS_POINT;
    Composition.ptCurrentPos.x = Area.left;
    Composition.ptCurrentPos.y = Area.top;
    ImmSetCompositionWindow(Ime, &Composition);

    CANDIDATEFORM Candidate = {};
    Candidate.dwIndex = 0;
    Candidate.dwStyle = CFS_EXCLUDE;
    Candidate.ptCurrentPos.x = Area.left;
    Candidate.ptCurrentPos.y = Area.bottom;
    Candidate.rcArea = Area;
    ImmSetCandidateWindow(Ime, &Candidate);

    ImmReleaseContext(m_Window, Ime);
}

/* Asks the IME to commit; the result arrives through the usual composition messages */
VOID
CtiServicesManager::CompleteComposition()
{
    if (!m_Composing)
        return;

    if (m_Window)
    {
        HIMC Ime = ImmGetContext(m_Window);
        if (Ime)
        {
            ImmNotifyIME(Ime, NI_COMPOSITIONSTR, CPS_COMPLETE, 0);
            ImmReleaseContext(m_Window, Ime);
        }
    }

    if (m_Composing && m_Focused)
        OnEndComposition();
    m_Composing = FALSE;
}
