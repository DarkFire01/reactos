/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Core.CoreCursor, a Win32 cursor by type or by resource id
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "uiabi.hpp"

namespace
{
    /* Hands the Win32 cursor behind a CoreCursor to the window, which sets it */
    struct __declspec(uuid("491d7888-4df3-41a1-bf52-49378b53f1b1")) __declspec(novtable) ICursorHandle : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetHandle(HCURSOR *Cursor) = 0;
    };

    /* The system cursor of each type; Custom loads from the application's resources instead */
    const LPCWSTR SystemCursors[] = {
        IDC_ARROW,  IDC_CROSS,  nullptr,  IDC_HAND,    IDC_HELP,    IDC_IBEAM, IDC_SIZEALL, IDC_SIZENESW,
        IDC_SIZENS, IDC_SIZENWSE, IDC_SIZEWE, IDC_NO, IDC_UPARROW, IDC_WAIT,  MAKEINTRESOURCEW(32671), MAKEINTRESOURCEW(32672),
    };

    typedef HCURSOR (WINAPI *PFN_CURSOR_FROM_BITMAP)(UINT32 Width, UINT32 Height, UINT32 HotspotX, UINT32 HotspotY, UINT32 Arg5, UINT32 Arg6,
                                                     const BYTE *ColorBits, UINT32 ColorStride, UINT32 ColorSize, const BYTE *MaskBits,
                                                     UINT32 MaskStride, UINT32 MaskSize);

    PFN_CURSOR_FROM_BITMAP
    CursorFromBitmap()
    {
        HMODULE User32 = GetModuleHandleW(L"user32.dll");
        return User32 ? (PFN_CURSOR_FROM_BITMAP)GetProcAddress(User32, "CreateCursorFromBitmap") : nullptr;
    }

    class CoreCursor final : public rt::Object<CoreCursor, wuc::ICoreCursor, rt::Cloaked<ICursorHandle>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreCursor"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(wuc::ICoreCursor), __uuidof(IWeakReferenceSource) };
            return List;
        }

        /* An unknown type, or Custom without a resource id, makes a cursor with no Win32 cursor behind it */
        CoreCursor(
            wuc::CoreCursorType Type,
            UINT32 Id) noexcept : m_Type(Type)
        {
            if (Type == wuc::CoreCursorType_Custom)
            {
                if (!LOWORD(Id))
                    return;
                m_Cursor = LoadCursorW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(LOWORD(Id)));
            }
            else if ((UINT32)Type < ARRAYSIZE(SystemCursors))
            {
                m_Cursor = LoadCursorW(nullptr, SystemCursors[Type]);
            }
            else
            {
                return;
            }
            m_Id = Id;
        }

        /* A custom cursor drawn from a bitmap; it lives as long as the process, as on Windows */
        explicit CoreCursor(
            _In_ HCURSOR Drawn) noexcept : m_Type(wuc::CoreCursorType_Custom), m_Cursor(Drawn)
        {
        }

        STDMETHODIMP
        get_Id(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Id;
            return S_OK;
        }

        STDMETHODIMP
        get_Type(
            wuc::CoreCursorType *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Type;
            return S_OK;
        }

        STDMETHODIMP
        GetHandle(
            HCURSOR *Cursor) override
        {
            if (!Cursor)
                return E_POINTER;
            *Cursor = m_Cursor;
            return S_OK;
        }

    private:
        const wuc::CoreCursorType m_Type;
        UINT32 m_Id = 0;
        HCURSOR m_Cursor = nullptr;
    };

    class CoreCursorFactory final
        : public rt::ActivationFactory<CoreCursorFactory, wuc::ICoreCursorFactory, rt::Cloaked<cwabi::ICoreCursorBitmapFactory>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreCursor"; }

        STDMETHODIMP
        CreateCursor(
            wuc::CoreCursorType Type,
            UINT32 Id,
            wuc::ICoreCursor **Cursor) override
        {
            if (!Cursor)
                return Reject();
            return CwCreateCursor(Type, Id, Cursor);
        }

        STDMETHODIMP
        CreateBitmapCursor(
            UINT32 Width,
            UINT32 Height,
            UINT32 HotspotX,
            UINT32 HotspotY,
            UINT32 Arg5,
            UINT32 Arg6,
            const BYTE *ColorBits,
            UINT32 ColorStride,
            UINT32 ColorSize,
            const BYTE *MaskBits,
            UINT32 MaskStride,
            UINT32 MaskSize,
            wuc::ICoreCursor **Cursor) override
        {
            if (!Cursor)
                return Reject();

            PFN_CURSOR_FROM_BITMAP Create = CursorFromBitmap();
            if (!Create)
                return E_NOTIMPL;

            HCURSOR Drawn = Create(Width, Height, HotspotX, HotspotY, Arg5, Arg6, ColorBits, ColorStride, ColorSize, MaskBits, MaskStride, MaskSize);
            if (!Drawn)
            {
                const HRESULT Status = HRESULT_FROM_WIN32(GetLastError());
                return FAILED(Status) ? Status : S_OK;
            }
            return rt::MakeAs<wuc::ICoreCursor>(new (std::nothrow) CoreCursor(Drawn), Cursor);
        }

    private:
        static HRESULT
        Reject()
        {
            RoOriginateErrorW(E_INVALIDARG, 6, L"cursor");
            return E_INVALIDARG;
        }
    };
}

HRESULT
CwCreateCursor(
    _In_ wuc::CoreCursorType Type,
    _In_ UINT32 Id,
    _Outptr_ wuc::ICoreCursor **Cursor) noexcept
{
    return rt::MakeAs<wuc::ICoreCursor>(new (std::nothrow) CoreCursor(Type, Id), Cursor);
}

HCURSOR
CwCursorHandle(
    _In_opt_ wuc::ICoreCursor *Cursor) noexcept
{
    rt::ComPtr<ICursorHandle> Source;
    HCURSOR Handle = nullptr;

    if (Cursor && SUCCEEDED(Cursor->QueryInterface(__uuidof(ICursorHandle), Source.PutVoid())))
        Source->GetHandle(&Handle);
    return Handle;
}

HRESULT
CwCreateCoreCursorFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CoreCursorFactory>(Factory);
}
