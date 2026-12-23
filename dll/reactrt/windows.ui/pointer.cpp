/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Input.PointerPoint and Windows.Devices.Input.PointerDevice
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

#include <cfloat>
#include <cmath>

template <>
struct rt::InterfaceName<wfc::IVector<wui::PointerPoint *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVector`1<Windows.UI.Input.PointerPoint>";
};

template <>
struct rt::InterfaceName<wfc::IVectorView<wui::PointerPoint *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.Input.PointerPoint>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wui::PointerPoint *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.UI.Input.PointerPoint>";
};

template <>
struct rt::InterfaceName<wfc::IVectorView<wdi::PointerDeviceUsage>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Devices.Input.PointerDeviceUsage>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wdi::PointerDeviceUsage>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Devices.Input.PointerDeviceUsage>";
};

template <>
struct rt::InterfaceName<wfc::IVectorView<wdi::PointerDevice *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Devices.Input.PointerDevice>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wdi::PointerDevice *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Devices.Input.PointerDevice>";
};

/* An interface Windows lists in GetIids of PointerDevice without publishing it */
static const IID IID_CwPointerDeviceSource = { 0x5cf79b90, 0xf6a6, 0x4741, { 0x99, 0xfb, 0xa8, 0x7d, 0x72, 0x92, 0x4c, 0x05 } };

/* Hands the sample of one of this module's points to the rest of the module */
struct __declspec(uuid("5959fede-962c-4c02-80c3-9f5a78cd6f39")) __declspec(novtable) ICwPointerSample : IUnknown
{
    virtual void STDMETHODCALLTYPE GetSample(CW_POINTER_SAMPLE *Sample) = 0;
    virtual void STDMETHODCALLTYPE GetTransform(wui::IPointerPointTransform **Transform) = 0;
};

/* The mouse is always pointer 1 */
#define CW_MOUSE_POINTER_ID 1

/* user32's CW_POINTER_DEVICE_INFO and its device types */
#define CW_DEVICE_INTEGRATED_PEN 1
#define CW_DEVICE_EXTERNAL_PEN 2
#define CW_DEVICE_TOUCH 3

typedef struct _CW_POINTER_DEVICE_INFO
{
    DWORD DisplayOrientation;
    HANDLE Device;
    DWORD DeviceType;
    HMONITOR Monitor;
    ULONG StartingCursorId;
    USHORT MaxActiveContacts;
    WCHAR ProductString[520];
} CW_POINTER_DEVICE_INFO;

namespace
{
    HRESULT
    Fail(
        _In_ HRESULT Error) noexcept
    {
        RoOriginateError(Error, nullptr);
        return Error;
    }

    std::mutex RememberedLock;
    std::vector<CW_POINTER_SAMPLE> Remembered;

    typedef BOOL (WINAPI *PFN_GET_POINTER_DEVICE_RECTS)(HANDLE, RECT *, RECT *);
    typedef BOOL (WINAPI *PFN_GET_POINTER_DEVICES)(UINT32 *, CW_POINTER_DEVICE_INFO *);
    typedef BOOL (WINAPI *PFN_GET_POINTER_DEVICE)(HANDLE, CW_POINTER_DEVICE_INFO *);
    typedef BOOL (WINAPI *PFN_GET_POINTER_INFO)(UINT32, CW_POINTER_INFO *);
    typedef UINT (WINAPI *PFN_GET_DPI_FOR_SYSTEM)(VOID);
    typedef HANDLE (WINAPI *PFN_GET_THREAD_DPI_AWARENESS_CONTEXT)(VOID);
    typedef INT (WINAPI *PFN_GET_AWARENESS_FROM_DPI_AWARENESS_CONTEXT)(HANDLE);

    FARPROC
    User32Export(
        _In_ LPCSTR Name) noexcept
    {
        HMODULE User32 = GetModuleHandleW(L"user32.dll");
        return User32 ? GetProcAddress(User32, Name) : nullptr;
    }

    /* user32's INPUT_TRANSFORM: a row major 4x4 matrix taking window DIPs to screen pixels */
    struct CW_INPUT_TRANSFORM
    {
        FLOAT M[4][4];
    };

    /* An affine 2d matrix laid out like D2D_MATRIX_3X2_F */
    struct CW_MATRIX_3X2
    {
        FLOAT M11;
        FLOAT M12;
        FLOAT M21;
        FLOAT M22;
        FLOAT Dx;
        FLOAT Dy;
    };

    typedef BOOL (WINAPI *PFN_GET_POINTER_INPUT_TRANSFORM)(UINT32, UINT32, CW_INPUT_TRANSFORM *);

    constexpr DWORD CwPointerFlagHasTransform = 0x00400000;
    constexpr INT CwPerMonitorDpiAware = 2;

    /* DISPLAYCONFIG_ROTATION values of POINTER_DEVICE_INFO */
    constexpr DWORD CwRotate90 = 2;
    constexpr DWORD CwRotate180 = 3;
    constexpr DWORD CwRotate270 = 4;

    void
    IdentityTransform(
        _Out_ CW_INPUT_TRANSFORM *Transform) noexcept
    {
        *Transform = {};
        for (int Index = 0; Index < 4; Index++)
            Transform->M[Index][Index] = 1.0f;
    }

    /* Scale the inferred window transform uses: system DPI unless the thread is per monitor aware */
    FLOAT
    LegacyScale(
        _In_opt_ HWND Window) noexcept
    {
        auto GetContext = (PFN_GET_THREAD_DPI_AWARENESS_CONTEXT)User32Export("GetThreadDpiAwarenessContext");
        auto GetAwareness = (PFN_GET_AWARENESS_FROM_DPI_AWARENESS_CONTEXT)User32Export("GetAwarenessFromDpiAwarenessContext");
        auto GetSystemDpi = (PFN_GET_DPI_FOR_SYSTEM)User32Export("GetDpiForSystem");

        if (GetContext && GetAwareness && GetSystemDpi && GetAwareness(GetContext()) != CwPerMonitorDpiAware)
        {
            const FLOAT Scale = (FLOAT)(MulDiv(GetSystemDpi(), 100, USER_DEFAULT_SCREEN_DPI) / 100.0);
            if (Scale != 0.0f)
                return Scale;
        }
        return (FLOAT)((INT)(CwScaleForWindow(Window) * 100.0f + 0.5f) / 100.0);
    }

    /* Scale and offset that take the client area in DIPs to its place on the screen */
    void
    InferWindowTransform(
        _In_opt_ HWND Window,
        _Out_ CW_INPUT_TRANSFORM *Transform) noexcept
    {
        RECT Client = {};

        IdentityTransform(Transform);
        if (!GetClientRect(Window, &Client))
            return;

        POINT Origin = { Client.left, Client.top };
        POINT Corner = { Client.right, Client.bottom };
        MapWindowPoints(Window, nullptr, &Origin, 1);
        MapWindowPoints(Window, nullptr, &Corner, 1);

        const FLOAT Scale = LegacyScale(Window);
        const FLOAT Left = (FLOAT)Client.left / Scale;
        const FLOAT Top = (FLOAT)Client.top / Scale;
        const FLOAT Width = (FLOAT)(Client.right - Client.left) / Scale;
        const FLOAT Height = (FLOAT)(Client.bottom - Client.top) / Scale;
        const FLOAT ScreenX = (FLOAT)Origin.x;
        const FLOAT ScreenY = (FLOAT)Origin.y;
        const FLOAT SpanX = (FLOAT)(Corner.x - Origin.x);
        const FLOAT SpanY = (FLOAT)(Corner.y - Origin.y);

        if (Width != 0.0f)
        {
            Transform->M[0][0] = SpanX / Width;
            Transform->M[3][0] = ((Left + Width) * ScreenX - (ScreenX + SpanX) * Left) / Width;
        }
        else
        {
            Transform->M[3][0] = ScreenX - Left;
        }

        if (Height != 0.0f)
        {
            Transform->M[1][1] = SpanY / Height;
            Transform->M[3][1] = ((Top + Height) * ScreenY - (ScreenY + SpanY) * Top) / Height;
        }
        else
        {
            Transform->M[3][1] = ScreenY - Top;
        }
    }

    /* One transform per frame, newest first: user32's when the frame has one, else inferred from the target window */
    void
    FrameTransforms(
        _In_ const CW_POINTER_INFO &Info,
        _In_ UINT32 Count,
        _Inout_ std::vector<CW_INPUT_TRANSFORM> *Transforms)
    {
        auto GetTransform = (PFN_GET_POINTER_INPUT_TRANSFORM)User32Export("GetPointerInputTransform");
        CW_INPUT_TRANSFORM Inferred;

        Transforms->resize(Count);
        if ((Info.Flags & CwPointerFlagHasTransform) && GetTransform && GetTransform(Info.PointerId, Count, Transforms->data()))
            return;
        InferWindowTransform(Info.Target, &Inferred);
        std::fill(Transforms->begin(), Transforms->end(), Inferred);
    }

    /* The transform of the frame a pointer is on now */
    void
    CurrentTransform(
        _In_ UINT32 PointerId,
        _Out_ CW_INPUT_TRANSFORM *Transform) noexcept
    {
        auto GetInfo = (PFN_GET_POINTER_INFO)User32Export("GetPointerInfo");
        auto GetTransform = (PFN_GET_POINTER_INPUT_TRANSFORM)User32Export("GetPointerInputTransform");
        CW_POINTER_INFO Info = {};

        if (!GetInfo || !GetInfo(PointerId, &Info))
        {
            InferWindowTransform(nullptr, Transform);
            return;
        }
        if ((Info.Flags & CwPointerFlagHasTransform) && GetTransform && GetTransform(PointerId, 1, Transform))
            return;
        InferWindowTransform(Info.Target, Transform);
    }

    /* Solves the transform for the window point that lands on a screen point; FLT_MAX when there is none */
    wf::Point
    ScreenToRelative(
        _In_ const CW_INPUT_TRANSFORM &Transform,
        _In_ FLOAT X,
        _In_ FLOAT Y) noexcept
    {
        const FLOAT (&M)[4][4] = Transform.M;
        const FLOAT A = X * M[0][3] - M[0][0];
        const FLOAT B = Y * M[0][3] - M[0][1];
        const FLOAT C = X * M[1][3] - M[1][0];
        const FLOAT D = Y * M[1][3] - M[1][1];

        if (A * D == C * B)
            return { FLT_MAX, FLT_MAX };

        const FLOAT Determinant = A * D - C * B;
        const FLOAT E = X * M[3][3] - M[3][0];
        const FLOAT F = Y * M[3][3] - M[3][1];
        return { (F * C - E * D) / Determinant, (E * B - F * A) / Determinant };
    }

    /* A screen rectangle in window DIPs: the box around its mapped corners, centered on its mapped center */
    wf::Rect
    ScreenRectToRelative(
        _In_ const CW_INPUT_TRANSFORM &Transform,
        _In_ const wf::Rect &Rect) noexcept
    {
        const FLOAT Right = Rect.X + Rect.Width;
        const FLOAT Bottom = Rect.Y + Rect.Height;
        const wf::Point Center = ScreenToRelative(Transform, Rect.Width * 0.5f + Rect.X, Rect.Height * 0.5f + Rect.Y);
        const wf::Point Corners[4] = { ScreenToRelative(Transform, Rect.X, Rect.Y), ScreenToRelative(Transform, Right, Rect.Y),
                                       ScreenToRelative(Transform, Right, Bottom), ScreenToRelative(Transform, Rect.X, Bottom) };
        FLOAT HalfWidth = 0.0f;
        FLOAT HalfHeight = 0.0f;

        for (const wf::Point &Corner : Corners)
        {
            HalfWidth += fabsf(Center.X - Corner.X);
            HalfHeight += fabsf(Center.Y - Corner.Y);
        }
        HalfWidth *= 0.25f;
        HalfHeight *= 0.25f;
        return { Center.X - HalfWidth, Center.Y - HalfHeight, HalfWidth + HalfWidth, HalfHeight + HalfHeight };
    }

    /* A HIMETRIC device location placed on the display through the device rectangles, then into window DIPs */
    wf::Point
    HimetricToRelative(
        _In_ const CW_INPUT_TRANSFORM &Transform,
        _In_ POINT Himetric,
        _In_ const RECT &Display,
        _In_ const RECT &Device) noexcept
    {
        const FLOAT X = ((FLOAT)Himetric.x - (FLOAT)Device.left) * (FLOAT)(Display.right - Display.left) / (FLOAT)(Device.right - Device.left) +
                        (FLOAT)Display.left;
        const FLOAT Y = ((FLOAT)Himetric.y - (FLOAT)Device.top) * (FLOAT)(Display.bottom - Display.top) / (FLOAT)(Device.bottom - Device.top) +
                        (FLOAT)Display.top;
        return ScreenToRelative(Transform, X, Y);
    }

    /* The 2d inverse of an input transform; fails for projective or singular transforms */
    bool
    InverseMatrix(
        _In_ const CW_INPUT_TRANSFORM &Transform,
        _Out_ CW_MATRIX_3X2 *Inverse) noexcept
    {
        const FLOAT (&M)[4][4] = Transform.M;
        const FLOAT W = M[3][3];

        *Inverse = {};
        if (M[0][3] != 0.0f || M[1][3] != 0.0f || M[2][3] != 0.0f || W == 0.0f)
            return false;

        const FLOAT A = M[0][0] / W;
        const FLOAT B = M[0][1] / W;
        const FLOAT C = M[1][0] / W;
        const FLOAT D = M[1][1] / W;
        const FLOAT X = M[3][0] / W;
        const FLOAT Y = M[3][1] / W;
        const FLOAT Determinant = D * A - C * B;
        if (Determinant == 0.0f)
            return false;

        const FLOAT Reciprocal = 1.0f / Determinant;
        if (!std::isfinite(Reciprocal))
            return false;

        Inverse->M11 = D * Reciprocal;
        Inverse->M12 = -B * Reciprocal;
        Inverse->M21 = -C * Reciprocal;
        Inverse->M22 = A * Reciprocal;
        Inverse->Dx = (Y * C - D * X) * Reciprocal;
        Inverse->Dy = (X * B - Y * A) * Reciprocal;
        return true;
    }

    /* Drops translation and divides out the scale of each axis, keeping the rotation */
    bool
    ExtractRotation(
        _Inout_ CW_MATRIX_3X2 *Matrix) noexcept
    {
        Matrix->Dx = 0.0f;
        Matrix->Dy = 0.0f;

        const FLOAT FirstLength = sqrtf(Matrix->M21 * Matrix->M21 + Matrix->M11 * Matrix->M11);
        if (FirstLength == 0.0f)
            return false;

        const FLOAT UnitX = Matrix->M11 / FirstLength;
        const FLOAT UnitY = Matrix->M21 / FirstLength;
        const FLOAT Along = UnitY * Matrix->M22 + UnitX * Matrix->M12;
        const FLOAT RestY = Matrix->M22 - Along * UnitY;
        const FLOAT RestX = Matrix->M12 - Along * UnitX;
        const FLOAT SecondLength = sqrtf(RestY * RestY + RestX * RestX);
        if (SecondLength == 0.0f)
            return false;

        Matrix->M11 /= FirstLength;
        Matrix->M21 /= FirstLength;
        Matrix->M12 /= SecondLength;
        Matrix->M22 /= SecondLength;
        return true;
    }

    /* A mirrored axis reverses the direction angles turn in */
    FLOAT
    AdjustAngleSign2dMatrix(
        _In_ const CW_MATRIX_3X2 &Matrix,
        _In_ FLOAT Angle) noexcept
    {
        if (Matrix.M11 < 0.0f)
            Angle = -Angle;
        if (Matrix.M22 < 0.0f)
            Angle = -Angle;
        return Angle;
    }

    /* Degrees an angle points to after the matrix acts on its direction */
    FLOAT
    TransformAngle2dMatrix(
        _In_ const CW_MATRIX_3X2 &Matrix,
        _In_ FLOAT Angle) noexcept
    {
        if (Matrix.M12 == 0.0f && Matrix.M21 == 0.0f && fabsf(Matrix.M11) == fabsf(Matrix.M22))
            return AdjustAngleSign2dMatrix(Matrix, Angle);

        const double Radians = Angle * 0.0174532925199433;
        const FLOAT Cosine = (FLOAT)cos(Radians);
        const FLOAT Sine = (FLOAT)sin(Radians);
        const FLOAT Y = (Sine * Matrix.M22 + Cosine * Matrix.M12 + Matrix.Dy) - Matrix.Dy;
        const FLOAT X = (Sine * Matrix.M21 + Cosine * Matrix.M11 + Matrix.Dx) - Matrix.Dx;
        return (FLOAT)(atan2(Y, X) * 57.29577951308232);
    }

    /* Display rotation of an integrated digitizer; 0 for anything else */
    DWORD
    IntegratedRotation(
        _In_opt_ HANDLE Device) noexcept
    {
        auto GetDevice = (PFN_GET_POINTER_DEVICE)User32Export("GetPointerDevice");
        CW_POINTER_DEVICE_INFO Info = {};

        if (!Device || !GetDevice || !GetDevice(Device, &Info))
            return 0;
        if (Info.DeviceType != CW_DEVICE_INTEGRATED_PEN && Info.DeviceType != CW_DEVICE_TOUCH)
            return 0;
        return Info.DisplayOrientation;
    }

    /* Tilt in the frame of the window: undoes the display rotation, then the rotation of the input transform */
    void
    TransformTilt(
        _In_ DWORD Rotation,
        _In_ const CW_INPUT_TRANSFORM &Transform,
        _Inout_ FLOAT *TiltX,
        _Inout_ FLOAT *TiltY) noexcept
    {
        const FLOAT X = *TiltX;
        const FLOAT Y = *TiltY;
        CW_MATRIX_3X2 Inverse;

        if (Rotation == CwRotate90)
        {
            *TiltX = -Y;
            *TiltY = X;
        }
        else if (Rotation == CwRotate180)
        {
            *TiltX = -X;
            *TiltY = -Y;
        }
        else if (Rotation == CwRotate270)
        {
            *TiltX = Y;
            *TiltY = -X;
        }

        if (InverseMatrix(Transform, &Inverse) && ExtractRotation(&Inverse))
        {
            const FLOAT RotatedX = *TiltX;
            *TiltX = Inverse.M21 * *TiltY + Inverse.M11 * RotatedX;
            *TiltY = Inverse.M12 * RotatedX + Inverse.M22 * *TiltY;
        }
    }

    /* A clockwise angle in the frame of the window, wrapped into [0, 360) */
    FLOAT
    TransformRotation(
        _In_ DWORD Rotation,
        _In_ const CW_INPUT_TRANSFORM &Transform,
        _In_ FLOAT Angle) noexcept
    {
        CW_MATRIX_3X2 Inverse;

        if (Rotation == CwRotate90)
            Angle -= 90.0f;
        else if (Rotation == CwRotate180)
            Angle -= 180.0f;
        else if (Rotation == CwRotate270)
            Angle -= 270.0f;

        if (InverseMatrix(Transform, &Inverse))
            Angle = -TransformAngle2dMatrix(Inverse, -Angle);
        return Angle - floorf(Angle / 360.0f) * 360.0f;
    }

    /* Copies out an interface element of a vector, adding the reference the caller owns */
    template <class T>
    HRESULT
    CopyElement(
        _In_ const T &Source,
        _Out_ T *Target) noexcept
    {
        *Target = Source;
        if constexpr (std::is_pointer_v<T>)
        {
            if (Source)
                Source->AddRef();
        }
        return S_OK;
    }

    template <class T>
    struct Element
    {
        using Abi = T;
        using Storage = T;
        static Abi Borrow(const Storage &Slot) noexcept { return Slot; }
    };

    template <class I>
    struct Element<I *>
    {
        using Abi = I *;
        using Storage = rt::ComPtr<I>;
        static Abi Borrow(const Storage &Slot) noexcept { return Slot.Get(); }
    };

    /* An iterator over a snapshot of a vector */
    template <class Public, class Abi>
    class SnapshotIterator final : public rt::Object<SnapshotIterator<Public, Abi>, wfc::IIterator<Public>>
    {
        using Slot = typename Element<Abi>::Storage;

    public:
        static const wchar_t *ClassName() { return rt::InterfaceName<wfc::IIterator<Public>>::Value; }

        explicit SnapshotIterator(
            std::shared_ptr<const std::vector<Slot>> Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        get_Current(
            Abi *Current) override
        {
            if (!Current)
                return E_POINTER;
            if (m_Index >= m_Items->size())
                return E_BOUNDS;
            return CopyElement(Element<Abi>::Borrow((*m_Items)[m_Index]), Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Index < m_Items->size())
                m_Index++;
            *Value = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            Abi *Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Index < m_Items->size())
                CopyElement(Element<Abi>::Borrow((*m_Items)[m_Index++]), &Items[(*Actual)++]);
            return S_OK;
        }

    private:
        std::shared_ptr<const std::vector<Slot>> m_Items;
        size_t m_Index = 0;
    };

    /* A read only view over a fixed list */
    template <class Public, class Abi>
    class SnapshotView final : public rt::Object<SnapshotView<Public, Abi>, wfc::IVectorView<Public>, wfc::IIterable<Public>>
    {
        using Slot = typename Element<Abi>::Storage;

    public:
        static const wchar_t *ClassName() { return rt::InterfaceName<wfc::IVectorView<Public>>::Value; }

        explicit SnapshotView(
            std::shared_ptr<const std::vector<Slot>> Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            Abi *Item) override
        {
            if (!Item)
                return E_POINTER;
            if (Index >= m_Items->size())
                return E_BOUNDS;
            return CopyElement(Element<Abi>::Borrow((*m_Items)[Index]), Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = (UINT32)m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            Abi Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_Items->size(); Position++)
            {
                if (Same(Element<Abi>::Borrow((*m_Items)[Position]), Value))
                {
                    *Index = (UINT32)Position;
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            Abi *Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_Items->size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Items->size() && *Actual < Capacity; Position++)
                CopyElement(Element<Abi>::Borrow((*m_Items)[Position]), &Items[(*Actual)++]);
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Public> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<Public>>(new (std::nothrow) SnapshotIterator<Public, Abi>(m_Items), Iterator);
        }

    private:
        static bool
        Same(
            const Abi &Left,
            const Abi &Right) noexcept
        {
            if constexpr (std::is_pointer_v<Abi>)
                return Left == Right;
            else
                return memcmp(&Left, &Right, sizeof(Left)) == 0;
        }

        std::shared_ptr<const std::vector<Slot>> m_Items;
    };

    /* The vector GetIntermediatePoints hands out, owned by the caller */
    class PointVector final : public rt::Object<PointVector, wfc::IVector<wui::PointerPoint *>, wfc::IIterable<wui::PointerPoint *>>
    {
        using Slot = rt::ComPtr<wui::IPointerPoint>;

    public:
        static const wchar_t *ClassName() { return rt::InterfaceName<wfc::IVector<wui::PointerPoint *>>::Value; }
        static bool Agile() noexcept { return false; }

        HRESULT
        Fill(
            _In_ std::span<wui::IPointerPoint *const> Points) noexcept
        {
            try
            {
                for (wui::IPointerPoint *Point : Points)
                    m_Items.push_back(Slot(Point));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            wui::IPointerPoint **Item) override
        {
            if (!Item)
                return E_POINTER;
            if (Index >= m_Items.size())
                return E_BOUNDS;
            return m_Items[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = (UINT32)m_Items.size();
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            wfc::IVectorView<wui::PointerPoint *> **View) override
        {
            std::shared_ptr<std::vector<Slot>> Copy;
            try
            {
                Copy = std::make_shared<std::vector<Slot>>(m_Items);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return rt::MakeAs<wfc::IVectorView<wui::PointerPoint *>>(
                new (std::nothrow) SnapshotView<wui::PointerPoint *, wui::IPointerPoint *>(std::move(Copy)), View);
        }

        STDMETHODIMP
        IndexOf(
            wui::IPointerPoint *Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_Items.size(); Position++)
            {
                if (m_Items[Position].Get() == Value)
                {
                    *Index = (UINT32)Position;
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            wui::IPointerPoint *Item) override
        {
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items[Index] = Item;
            return S_OK;
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            wui::IPointerPoint *Item) override
        {
            if (Index > m_Items.size())
                return E_BOUNDS;
            try
            {
                m_Items.insert(m_Items.begin() + Index, Slot(Item));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        RemoveAt(
            UINT32 Index) override
        {
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items.erase(m_Items.begin() + Index);
            return S_OK;
        }

        STDMETHODIMP
        Append(
            wui::IPointerPoint *Item) override
        {
            return InsertAt((UINT32)m_Items.size(), Item);
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            if (m_Items.empty())
                return E_BOUNDS;
            m_Items.pop_back();
            return S_OK;
        }

        STDMETHODIMP
        Clear() override
        {
            m_Items.clear();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            wui::IPointerPoint **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_Items.size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Items.size() && *Actual < Capacity; Position++)
                m_Items[Position].CopyTo(&Items[(*Actual)++]);
            return S_OK;
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            wui::IPointerPoint **Items) override
        {
            if (Count && !Items)
                return E_POINTER;
            m_Items.clear();
            return Fill(std::span<wui::IPointerPoint *const>(Items, Count));
        }

        STDMETHODIMP
        First(
            wfc::IIterator<wui::PointerPoint *> **Iterator) override
        {
            std::shared_ptr<std::vector<Slot>> Copy;
            try
            {
                Copy = std::make_shared<std::vector<Slot>>(m_Items);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return rt::MakeAs<wfc::IIterator<wui::PointerPoint *>>(
                new (std::nothrow) SnapshotIterator<wui::PointerPoint *, wui::IPointerPoint *>(std::move(Copy)), Iterator);
        }

    private:
        std::vector<Slot> m_Items;
    };

    class PointerPointProperties final
        : public rt::Object<PointerPointProperties, wui::IPointerPointProperties, wui::IPointerPointProperties2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.PointerPointProperties"; }
        static bool Agile() noexcept { return false; }
        static constexpr ULONG WeakReferenceSlot = 1;

        PointerPointProperties(
            const CW_POINTER_SAMPLE &Sample,
            const CW_INPUT_TRANSFORM &Transform) noexcept : m_Sample(Oriented(Sample, Transform))
        {
        }

        STDMETHODIMP get_Pressure(FLOAT *Value) override { return Read(m_Sample.Pressure, Value); }
        STDMETHODIMP get_IsInverted(boolean *Value) override { return Flag(m_Sample.Inverted, Value); }
        STDMETHODIMP get_IsEraser(boolean *Value) override { return Flag(m_Sample.Eraser, Value); }
        STDMETHODIMP get_Orientation(FLOAT *Value) override { return Read(m_Sample.Orientation, Value); }
        STDMETHODIMP get_XTilt(FLOAT *Value) override { return Read(m_Sample.XTilt, Value); }
        STDMETHODIMP get_YTilt(FLOAT *Value) override { return Read(m_Sample.YTilt, Value); }
        STDMETHODIMP get_Twist(FLOAT *Value) override { return Read(m_Sample.Twist, Value); }
        STDMETHODIMP get_ContactRect(wf::Rect *Value) override { return Read(m_Sample.ContactRect, Value); }
        STDMETHODIMP get_ContactRectRaw(wf::Rect *Value) override { return Read(m_Sample.ContactRectRaw, Value); }
        STDMETHODIMP get_TouchConfidence(boolean *Value) override { return Flag(m_Sample.TouchConfidence, Value); }
        STDMETHODIMP get_IsLeftButtonPressed(boolean *Value) override { return Flag(m_Sample.Left, Value); }
        STDMETHODIMP get_IsRightButtonPressed(boolean *Value) override { return Flag(m_Sample.Right, Value); }
        STDMETHODIMP get_IsMiddleButtonPressed(boolean *Value) override { return Flag(m_Sample.Middle, Value); }
        STDMETHODIMP get_MouseWheelDelta(INT32 *Value) override { return Read(m_Sample.WheelDelta, Value); }
        STDMETHODIMP get_IsHorizontalMouseWheel(boolean *Value) override { return Flag(m_Sample.HorizontalWheel, Value); }
        STDMETHODIMP get_IsPrimary(boolean *Value) override { return Flag(m_Sample.Primary, Value); }
        STDMETHODIMP get_IsInRange(boolean *Value) override { return Flag(m_Sample.InRange, Value); }
        STDMETHODIMP get_IsCanceled(boolean *Value) override { return Flag(m_Sample.Canceled, Value); }
        STDMETHODIMP get_IsBarrelButtonPressed(boolean *Value) override { return Flag(m_Sample.Barrel, Value); }
        STDMETHODIMP get_IsXButton1Pressed(boolean *Value) override { return Flag(m_Sample.X1, Value); }
        STDMETHODIMP get_IsXButton2Pressed(boolean *Value) override { return Flag(m_Sample.X2, Value); }
        STDMETHODIMP get_PointerUpdateKind(wui::PointerUpdateKind *Value) override { return Read(m_Sample.UpdateKind, Value); }

        /* Raw HID usages come only with pen and touch frames, which this source does not keep */
        STDMETHODIMP
        HasUsage(
            UINT32 UsagePage,
            UINT32 UsageId,
            boolean *Value) override
        {
            UNREFERENCED_PARAMETER(UsagePage);
            UNREFERENCED_PARAMETER(UsageId);
            return Flag(FALSE, Value);
        }

        STDMETHODIMP
        GetUsageValue(
            UINT32 UsagePage,
            UINT32 UsageId,
            INT32 *Value) override
        {
            UNREFERENCED_PARAMETER(UsagePage);
            UNREFERENCED_PARAMETER(UsageId);
            if (!Value)
                return E_POINTER;
            *Value = 0;
            return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
        }

        STDMETHODIMP
        get_ZDistance(
            wf::IReference<FLOAT> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

    private:
        /* Tilt and angles of pen and touch frames turned into the frame of the window */
        static CW_POINTER_SAMPLE
        Oriented(
            const CW_POINTER_SAMPLE &Sample,
            const CW_INPUT_TRANSFORM &Transform) noexcept
        {
            CW_POINTER_SAMPLE Result = Sample;

            if (Sample.DeviceType != wdi::PointerDeviceType_Pen && Sample.DeviceType != wdi::PointerDeviceType_Touch)
                return Result;

            const DWORD Rotation = IntegratedRotation(Sample.Device);
            if (Sample.DeviceType == wdi::PointerDeviceType_Pen)
            {
                TransformTilt(Rotation, Transform, &Result.XTilt, &Result.YTilt);
                if (Sample.Twist != 0.0f)
                    Result.Twist = TransformRotation(Rotation, Transform, Sample.Twist);
            }
            else if (Sample.Orientation != 0.0f)
            {
                Result.Orientation = TransformRotation(Rotation, Transform, Sample.Orientation);
            }
            return Result;
        }

        template <class T>
        static HRESULT
        Read(
            const T &Source,
            T *Value) noexcept
        {
            if (!Value)
                return E_POINTER;
            *Value = Source;
            return S_OK;
        }

        static HRESULT
        Flag(
            BOOL Source,
            boolean *Value) noexcept
        {
            if (!Value)
                return E_POINTER;
            *Value = Source != FALSE;
            return S_OK;
        }

        const CW_POINTER_SAMPLE m_Sample;
    };

    class PointerPoint final : public rt::Object<PointerPoint, wui::IPointerPoint, cwabi::IPointerPointPhysicalPosition,
                                                 rt::Cloaked<ICwPointerSample>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.PointerPoint"; }
        static bool Agile() noexcept { return false; }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = { __uuidof(wui::IPointerPoint), __uuidof(IWeakReferenceSource), __uuidof(cwabi::IPointerPointPhysicalPosition) };
            return List;
        }

        PointerPoint(
            const CW_POINTER_SAMPLE &Sample,
            const CW_INPUT_TRANSFORM &Input) noexcept : m_Sample(Sample), m_Shown(Sample), m_Input(Input)
        {
        }

        /* Keeps the transform and reports both positions and both contact rectangles through it */
        HRESULT
        ApplyTransform(
            _In_ wui::IPointerPointTransform *Transform) noexcept
        {
            m_Transform = Transform;
            HRESULT Status = CwTransformPoint(Transform, m_Sample.Position, &m_Shown.Position);
            if (SUCCEEDED(Status))
                Status = CwTransformPoint(Transform, m_Sample.RawPosition, &m_Shown.RawPosition);
            if (SUCCEEDED(Status))
                Status = Transform->TransformBounds(m_Sample.ContactRect, &m_Shown.ContactRect);
            if (SUCCEEDED(Status))
                Status = Transform->TransformBounds(m_Sample.ContactRectRaw, &m_Shown.ContactRectRaw);
            return Status;
        }

        STDMETHODIMP
        get_PointerDevice(
            wdi::IPointerDevice **Value) override
        {
            if (!Value)
                return E_POINTER;
            return CwCreatePointerDevice(m_Sample.DeviceType, m_Sample.Device, Value);
        }

        STDMETHODIMP
        get_Position(
            wf::Point *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Shown.Position;
            return S_OK;
        }

        STDMETHODIMP
        get_RawPosition(
            wf::Point *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Shown.RawPosition;
            return S_OK;
        }

        /* The input as it came, before any transform */
        void STDMETHODCALLTYPE
        GetSample(
            CW_POINTER_SAMPLE *Sample) override
        {
            *Sample = m_Sample;
        }

        void STDMETHODCALLTYPE
        GetTransform(
            wui::IPointerPointTransform **Transform) override
        {
            *Transform = m_Transform.Get();
            if (*Transform)
                (*Transform)->AddRef();
        }

        /* IPointerPointPhysicalPosition */
        STDMETHODIMP
        get_IsPhysicalPositionSupported(
            boolean *Value) override
        {
            if (!Value)
                return Fail(E_POINTER);
            *Value = TRUE;
            return S_OK;
        }

        /* The himetric location in units of 1/96 inch */
        STDMETHODIMP
        get_PhysicalPosition(
            wf::Point *Value) override
        {
            if (!Value)
                return Fail(E_POINTER);
            Value->X = m_Sample.Himetric.x * (96.0f / 2540.0f);
            Value->Y = m_Sample.Himetric.y * (96.0f / 2540.0f);
            return S_OK;
        }

        STDMETHODIMP
        get_PointerId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.PointerId;
            return S_OK;
        }

        STDMETHODIMP
        get_FrameId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.FrameId;
            return S_OK;
        }

        STDMETHODIMP
        get_Timestamp(
            UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.Timestamp;
            return S_OK;
        }

        STDMETHODIMP
        get_IsInContact(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.InContact != FALSE;
            return S_OK;
        }

        /* The same properties object for every call */
        STDMETHODIMP
        get_Properties(
            wui::IPointerPointProperties **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (!m_Properties)
            {
                m_Properties = rt::Adopt<wui::IPointerPointProperties>(new (std::nothrow) PointerPointProperties(m_Shown, m_Input));
                if (!m_Properties)
                    return E_OUTOFMEMORY;
            }
            return m_Properties.CopyTo(Value);
        }

        const CW_POINTER_SAMPLE &Sample() const noexcept { return m_Sample; }

    private:
        const CW_POINTER_SAMPLE m_Sample;
        CW_POINTER_SAMPLE m_Shown;
        const CW_INPUT_TRANSFORM m_Input;
        rt::ComPtr<wui::IPointerPointTransform> m_Transform;
        std::mutex m_Lock;
        rt::ComPtr<wui::IPointerPointProperties> m_Properties;
    };

    using UsageView = SnapshotView<wdi::PointerDeviceUsage, wdi::PointerDeviceUsage>;

    class PointerDevice final : public rt::Object<PointerDevice, wdi::IPointerDevice, wdi::IPointerDevice2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Input.PointerDevice"; }
        static bool Agile() noexcept { return false; }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = { __uuidof(wdi::IPointerDevice), __uuidof(IWeakReferenceSource), __uuidof(wdi::IPointerDevice2),
                                        IID_CwPointerDeviceSource };
            return List;
        }

        PointerDevice(
            wdi::PointerDeviceType Type,
            BOOL Integrated,
            UINT32 Contacts,
            wf::Rect Physical,
            wf::Rect Screen,
            std::shared_ptr<const std::vector<wdi::PointerDeviceUsage>> Usages) noexcept
            : m_Type(Type), m_Integrated(Integrated != FALSE), m_Contacts(Contacts), m_Physical(Physical), m_Screen(Screen),
              m_Usages(std::move(Usages))
        {
        }

        STDMETHODIMP
        get_PointerDeviceType(
            wdi::PointerDeviceType *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Type;
            return S_OK;
        }

        STDMETHODIMP
        get_IsIntegrated(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Integrated;
            return S_OK;
        }

        STDMETHODIMP
        get_MaxContacts(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Contacts;
            return S_OK;
        }

        STDMETHODIMP
        get_PhysicalDeviceRect(
            wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Physical;
            return S_OK;
        }

        STDMETHODIMP
        get_ScreenRect(
            wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Screen;
            return S_OK;
        }

        STDMETHODIMP
        get_SupportedUsages(
            wfc::IVectorView<wdi::PointerDeviceUsage> **Value) override
        {
            return rt::MakeAs<wfc::IVectorView<wdi::PointerDeviceUsage>>(new (std::nothrow) UsageView(m_Usages), Value);
        }

        STDMETHODIMP
        get_MaxPointersWithZDistance(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            return S_OK;
        }

    private:
        const wdi::PointerDeviceType m_Type;
        const bool m_Integrated;
        const UINT32 m_Contacts;
        const wf::Rect m_Physical;
        const wf::Rect m_Screen;
        std::shared_ptr<const std::vector<wdi::PointerDeviceUsage>> m_Usages;
    };

    wf::Rect
    ScaledRect(
        _In_ const RECT &Source,
        _In_ FLOAT Divisor) noexcept
    {
        return { Source.left / Divisor, Source.top / Divisor, (Source.right - Source.left) / Divisor, (Source.bottom - Source.top) / Divisor };
    }

    std::shared_ptr<const std::vector<wdi::PointerDeviceUsage>>
    AxisUsages(
        _In_ const RECT &Range)
    {
        auto Usages = std::make_shared<std::vector<wdi::PointerDeviceUsage>>();
        wdi::PointerDeviceUsage Axis = {};
        Axis.UsagePage = 0x01;
        Axis.Usage = 0x30;
        Axis.MaxLogical = Range.right - Range.left;
        Axis.MaxPhysical = Axis.MaxLogical;
        Axis.PhysicalMultiplier = 1.0f;
        Usages->push_back(Axis);
        Axis.Usage = 0x31;
        Axis.MaxLogical = Range.bottom - Range.top;
        Axis.MaxPhysical = Axis.MaxLogical;
        Usages->push_back(Axis);
        return Usages;
    }

    /* The mouse spans the virtual screen; its device rectangle is in system DPI units */
    HRESULT
    CreateMouseDevice(
        _Outptr_ wdi::IPointerDevice **Result) noexcept
    {
        const RECT Screen = { GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                              GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                              GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
        auto GetDpiForSystemExport = (PFN_GET_DPI_FOR_SYSTEM)User32Export("GetDpiForSystem");
        const UINT SystemDpi = GetDpiForSystemExport ? GetDpiForSystemExport() : USER_DEFAULT_SCREEN_DPI;

        try
        {
            return rt::MakeAs<wdi::IPointerDevice>(
                new (std::nothrow) PointerDevice(wdi::PointerDeviceType_Mouse, FALSE, 1, ScaledRect(Screen, SystemDpi / (FLOAT)USER_DEFAULT_SCREEN_DPI),
                                                 ScaledRect(Screen, CwScaleForWindow(nullptr)), AxisUsages(Screen)),
                Result);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT
    CreateDeviceFromInfo(
        _In_ const CW_POINTER_DEVICE_INFO &Info,
        _Outptr_ wdi::IPointerDevice **Result) noexcept
    {
        auto GetRects = (PFN_GET_POINTER_DEVICE_RECTS)User32Export("GetPointerDeviceRects");
        RECT Device = {}, Display = {};
        MONITORINFO Monitor = { sizeof(Monitor) };
        wdi::PointerDeviceType Type = Info.DeviceType == CW_DEVICE_EXTERNAL_PEN || Info.DeviceType == CW_DEVICE_INTEGRATED_PEN
                                          ? wdi::PointerDeviceType_Pen
                                          : wdi::PointerDeviceType_Touch;

        if (!GetRects || !GetRects(Info.Device, &Device, &Display))
        {
            if (Info.Monitor && GetMonitorInfoW(Info.Monitor, &Monitor))
                Display = Monitor.rcMonitor;
            Device = Display;
        }

        try
        {
            return rt::MakeAs<wdi::IPointerDevice>(
                new (std::nothrow) PointerDevice(Type, Info.DeviceType == CW_DEVICE_INTEGRATED_PEN || Info.DeviceType == CW_DEVICE_TOUCH,
                                                 Info.MaxActiveContacts, ScaledRect(Device, 1.0f), ScaledRect(Display, CwScaleForWindow(nullptr)),
                                                 AxisUsages(Device)),
                Result);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    bool
    FindSample(
        _In_ UINT32 PointerId,
        _Out_ CW_POINTER_SAMPLE *Sample) noexcept
    {
        std::scoped_lock Lock(RememberedLock);
        for (const CW_POINTER_SAMPLE &Entry : Remembered)
        {
            if (Entry.PointerId == PointerId)
            {
                *Sample = Entry;
                return true;
            }
        }
        return false;
    }

    /* A point for the sample, seen through the transform when one is given; Input defaults to the current frame's */
    HRESULT
    CreatePoint(
        _In_ const CW_POINTER_SAMPLE &Sample,
        _In_opt_ wui::IPointerPointTransform *Transform,
        _In_opt_ const CW_INPUT_TRANSFORM *Input,
        _Outptr_ wui::IPointerPoint **Point) noexcept
    {
        CW_INPUT_TRANSFORM Current;

        *Point = nullptr;
        if (!Input)
        {
            CurrentTransform(Sample.PointerId, &Current);
            Input = &Current;
        }
        auto Created = rt::Make<PointerPoint>(Sample, *Input);
        if (!Created)
            return E_OUTOFMEMORY;
        if (Transform)
        {
            const HRESULT Status = Created->ApplyTransform(Transform);
            if (FAILED(Status))
                return Fail(Status);
        }
        *Point = static_cast<wui::IPointerPoint *>(Created.Detach());
        return S_OK;
    }

    /* user32 history entries for pen and touch, which older headers lack */
    struct CW_HISTORY_PEN_INFO
    {
        CW_POINTER_INFO Info;
        UINT32 PenFlags;
        UINT32 PenMask;
        UINT32 Pressure;
        UINT32 Rotation;
        INT32 TiltX;
        INT32 TiltY;
    };

    struct CW_HISTORY_TOUCH_INFO
    {
        CW_POINTER_INFO Info;
        UINT32 TouchFlags;
        UINT32 TouchMask;
        RECT Contact;
        RECT ContactRaw;
        UINT32 Orientation;
        UINT32 Pressure;
    };

    typedef BOOL (WINAPI *PFN_GET_POINTER_INFO_HISTORY)(UINT32, UINT32 *, CW_POINTER_INFO *);
    typedef BOOL (WINAPI *PFN_GET_POINTER_PEN_INFO_HISTORY)(UINT32, UINT32 *, CW_HISTORY_PEN_INFO *);
    typedef BOOL (WINAPI *PFN_GET_POINTER_TOUCH_INFO_HISTORY)(UINT32, UINT32 *, CW_HISTORY_TOUCH_INFO *);

    constexpr UINT32 CwPenBarrel = 0x1;
    constexpr UINT32 CwPenInverted = 0x2;
    constexpr UINT32 CwPenEraser = 0x4;

    constexpr UINT32 CwTouchMaskContactArea = 0x1;

    /* A history entry as a sample; positions come from its own location through its input transform */
    CW_POINTER_SAMPLE
    HistorySample(
        _In_ const CW_POINTER_SAMPLE &Current,
        _In_ const CW_POINTER_INFO &Entry,
        _In_ const CW_INPUT_TRANSFORM &Transform,
        _In_ const RECT &Display,
        _In_ const RECT &Device) noexcept
    {
        CW_POINTER_SAMPLE Sample = Current;
        const wf::Rect Pixel = { (FLOAT)Entry.PixelLocation.x, (FLOAT)Entry.PixelLocation.y, 0.0f, 0.0f };
        const wf::Rect PixelRaw = { (FLOAT)Entry.PixelLocationRaw.x, (FLOAT)Entry.PixelLocationRaw.y, 0.0f, 0.0f };

        Sample.FrameId = Entry.FrameId;
        if (Entry.Type == CW_PT_MOUSE || Entry.Type == CW_PT_TOUCHPAD)
        {
            Sample.Position = ScreenToRelative(Transform, Pixel.X, Pixel.Y);
            Sample.RawPosition = ScreenToRelative(Transform, PixelRaw.X, PixelRaw.Y);
        }
        else
        {
            Sample.Position = HimetricToRelative(Transform, Entry.HimetricLocation, Display, Device);
            Sample.RawPosition = HimetricToRelative(Transform, Entry.HimetricLocationRaw, Display, Device);
        }
        Sample.Himetric = Entry.HimetricLocation;
        Sample.Timestamp = Entry.PerformanceCount ? CwMicroseconds((LONGLONG)Entry.PerformanceCount) : 1000ull * Entry.Time;
        Sample.InContact = (Entry.Flags & POINTER_FLAG_INCONTACT) != 0;
        Sample.InRange = (Entry.Flags & POINTER_FLAG_INRANGE) != 0;
        Sample.Primary = (Entry.Flags & POINTER_FLAG_PRIMARY) != 0;
        Sample.Canceled = (Entry.Flags & POINTER_FLAG_CANCELED) != 0;
        Sample.TouchConfidence = (Entry.Flags & POINTER_FLAG_CONFIDENCE) != 0;
        Sample.Left = (Entry.Flags & POINTER_FLAG_FIRSTBUTTON) != 0;
        Sample.Right = (Entry.Flags & POINTER_FLAG_SECONDBUTTON) != 0;
        Sample.Middle = (Entry.Flags & POINTER_FLAG_THIRDBUTTON) != 0;
        Sample.X1 = (Entry.Flags & POINTER_FLAG_FOURTHBUTTON) != 0;
        Sample.X2 = (Entry.Flags & POINTER_FLAG_FIFTHBUTTON) != 0;
        Sample.UpdateKind = (wui::PointerUpdateKind)Entry.ButtonChangeType;
        Sample.ContactRect = ScreenRectToRelative(Transform, Pixel);
        Sample.ContactRectRaw = ScreenRectToRelative(Transform, PixelRaw);
        return Sample;
    }

    /* Pen and touch details of a history entry; a touch contact area replaces the point rectangles */
    void
    HistoryDetails(
        _Inout_ CW_POINTER_SAMPLE *Sample,
        _In_ const CW_INPUT_TRANSFORM &Transform,
        _In_opt_ const CW_HISTORY_PEN_INFO *Pen,
        _In_opt_ const CW_HISTORY_TOUCH_INFO *Touch) noexcept
    {
        if (Pen)
        {
            Sample->Pressure = Pen->Pressure / 1024.0f;
            Sample->Twist = (FLOAT)Pen->Rotation;
            Sample->XTilt = (FLOAT)Pen->TiltX;
            Sample->YTilt = (FLOAT)Pen->TiltY;
            Sample->Barrel = (Pen->PenFlags & CwPenBarrel) != 0;
            Sample->Inverted = (Pen->PenFlags & CwPenInverted) != 0;
            Sample->Eraser = (Pen->PenFlags & CwPenEraser) != 0;
        }
        else if (Touch)
        {
            if (Touch->TouchMask & CwTouchMaskContactArea)
            {
                const RECT &Area = Touch->Contact;
                const RECT &AreaRaw = Touch->ContactRaw;
                Sample->ContactRect = ScreenRectToRelative(Transform, { (FLOAT)Area.left, (FLOAT)Area.top, (FLOAT)(Area.right - Area.left),
                                                                        (FLOAT)(Area.bottom - Area.top) });
                Sample->ContactRectRaw = ScreenRectToRelative(Transform, { (FLOAT)AreaRaw.left, (FLOAT)AreaRaw.top,
                                                                           (FLOAT)(AreaRaw.right - AreaRaw.left),
                                                                           (FLOAT)(AreaRaw.bottom - AreaRaw.top) });
            }
            Sample->Orientation = (FLOAT)Touch->Orientation;
            if (Touch->Pressure)
                Sample->Pressure = Touch->Pressure / 1024.0f;
        }
    }

    HRESULT
    LastErrorResult(VOID) noexcept
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }

    /* Every frame user32 coalesced into the current one, newest first; empty when there is no history */
    HRESULT
    HistoryPoints(
        _In_ const CW_POINTER_SAMPLE &Current,
        _In_opt_ wui::IPointerPointTransform *Transform,
        _Inout_ std::vector<rt::ComPtr<wui::IPointerPoint>> *Points) noexcept
    {
        auto GetInfo = (PFN_GET_POINTER_INFO)User32Export("GetPointerInfo");
        auto GetHistory = (PFN_GET_POINTER_INFO_HISTORY)User32Export("GetPointerInfoHistory");
        auto GetRects = (PFN_GET_POINTER_DEVICE_RECTS)User32Export("GetPointerDeviceRects");
        std::vector<CW_POINTER_INFO> Infos;
        std::vector<CW_HISTORY_PEN_INFO> Pens;
        std::vector<CW_HISTORY_TOUCH_INFO> Touches;
        std::vector<CW_INPUT_TRANSFORM> Inputs;
        CW_POINTER_INFO Info = {};
        RECT Device = {};
        RECT Display = {};
        UINT32 Count;
        UINT32 Details;

        if (!GetInfo || !GetHistory || !GetInfo(Current.PointerId, &Info) || Info.HistoryCount <= 1)
            return S_OK;

        try
        {
            Count = Info.HistoryCount;
            Infos.resize(Count);
            if (!GetHistory(Current.PointerId, &Count, Infos.data()))
                return Fail(LastErrorResult());
            Count = std::min<UINT32>(Count, (UINT32)Infos.size());
            if (!Count)
                return S_OK;

            Details = Count;
            if (Info.Type == CW_PT_PEN)
            {
                auto GetPen = (PFN_GET_POINTER_PEN_INFO_HISTORY)User32Export("GetPointerPenInfoHistory");
                Pens.resize(Count);
                if (!GetPen || !GetPen(Current.PointerId, &Details, Pens.data()))
                    Details = 0;
                Pens.resize(std::min(Details, Count));
            }
            else if (Info.Type == CW_PT_TOUCH)
            {
                auto GetTouch = (PFN_GET_POINTER_TOUCH_INFO_HISTORY)User32Export("GetPointerTouchInfoHistory");
                Touches.resize(Count);
                if (!GetTouch || !GetTouch(Current.PointerId, &Details, Touches.data()))
                    Details = 0;
                Touches.resize(std::min(Details, Count));
            }

            /* Pen and touch locations are placed through the device rectangles */
            if (Info.Type != CW_PT_MOUSE && Info.Type != CW_PT_TOUCHPAD && (!GetRects || !GetRects(Info.Device, &Device, &Display)))
                return Fail(LastErrorResult());

            FrameTransforms(Info, Count, &Inputs);

            for (UINT32 Index = 0; Index < Count; Index++)
            {
                CW_POINTER_SAMPLE Sample = HistorySample(Current, Infos[Index], Inputs[Index], Display, Device);
                rt::ComPtr<wui::IPointerPoint> Point;

                HistoryDetails(&Sample,
                               Inputs[Index],
                               (Index < Pens.size()) ? &Pens[Index] : nullptr,
                               (Index < Touches.size()) ? &Touches[Index] : nullptr);
                const HRESULT Status = CreatePoint(Sample, Transform, &Inputs[Index], Point.Put());
                if (FAILED(Status))
                    return Status;
                Points->push_back(Point);
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    class PointerPointStatics final : public rt::ActivationFactory<PointerPointStatics, wui::IPointerPointStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.PointerPoint"; }

        STDMETHODIMP
        GetCurrentPoint(
            UINT32 PointerId,
            wui::IPointerPoint **Point) override
        {
            return GetCurrentPointTransformed(PointerId, nullptr, Point);
        }

        STDMETHODIMP
        GetIntermediatePoints(
            UINT32 PointerId,
            wfc::IVector<wui::PointerPoint *> **Points) override
        {
            return GetIntermediatePointsTransformed(PointerId, nullptr, Points);
        }

        STDMETHODIMP
        GetCurrentPointTransformed(
            UINT32 PointerId,
            wui::IPointerPointTransform *Transform,
            wui::IPointerPoint **Point) override
        {
            CW_POINTER_SAMPLE Sample;

            if (!Point)
                return Fail(E_INVALIDARG);
            *Point = nullptr;
            if (!FindSample(PointerId, &Sample))
                return E_INVALIDARG;
            return CreatePoint(Sample, Transform, nullptr, Point);
        }

        STDMETHODIMP
        GetIntermediatePointsTransformed(
            UINT32 PointerId,
            wui::IPointerPointTransform *Transform,
            wfc::IVector<wui::PointerPoint *> **Points) override
        {
            std::vector<rt::ComPtr<wui::IPointerPoint>> History;
            std::vector<wui::IPointerPoint *> List;
            rt::ComPtr<wui::IPointerPoint> Current;
            CW_POINTER_SAMPLE Sample;

            if (!Points)
                return Fail(E_INVALIDARG);
            *Points = nullptr;
            if (!FindSample(PointerId, &Sample))
                return E_INVALIDARG;

            HRESULT Status = HistoryPoints(Sample, Transform, &History);
            if (FAILED(Status))
                return Status;

            try
            {
                if (History.empty())
                {
                    Status = CreatePoint(Sample, Transform, nullptr, Current.Put());
                    if (FAILED(Status))
                        return Status;
                    List.push_back(Current.Get());
                }
                for (const rt::ComPtr<wui::IPointerPoint> &Point : History)
                    List.push_back(Point.Get());
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return CwCreatePointerVector(List, Points);
        }
    };

    using DeviceView = SnapshotView<wdi::PointerDevice *, wdi::IPointerDevice *>;

    class PointerDeviceStatics final : public rt::ActivationFactory<PointerDeviceStatics, wdi::IPointerDeviceStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Input.PointerDevice"; }

        STDMETHODIMP
        GetPointerDevice(
            UINT32 PointerId,
            wdi::IPointerDevice **Device) override
        {
            CW_POINTER_SAMPLE Sample;

            if (!Device)
                return E_POINTER;
            *Device = nullptr;
            if (PointerId == CW_MOUSE_POINTER_ID)
                return CreateMouseDevice(Device);
            if (!FindSample(PointerId, &Sample))
                return E_INVALIDARG;
            return CwCreatePointerDevice(Sample.DeviceType, Sample.Device, Device);
        }

        /* The mouse, then every pen and touch device user32 reports */
        STDMETHODIMP
        GetPointerDevices(
            wfc::IVectorView<wdi::PointerDevice *> **Devices) override
        {
            auto GetDevices = (PFN_GET_POINTER_DEVICES)User32Export("GetPointerDevices");
            std::vector<CW_POINTER_DEVICE_INFO> Infos;
            UINT32 Count = 0;

            if (!Devices)
                return E_POINTER;
            *Devices = nullptr;

            try
            {
                auto List = std::make_shared<std::vector<rt::ComPtr<wdi::IPointerDevice>>>();
                rt::ComPtr<wdi::IPointerDevice> Mouse;
                HRESULT Status = CreateMouseDevice(Mouse.Put());
                if (FAILED(Status))
                    return Status;
                List->push_back(Mouse);

                if (GetDevices && GetDevices(&Count, nullptr) && Count)
                {
                    Infos.resize(Count);
                    if (GetDevices(&Count, Infos.data()))
                    {
                        for (UINT32 Index = 0; Index < Count; Index++)
                        {
                            rt::ComPtr<wdi::IPointerDevice> Device;
                            if (SUCCEEDED(CreateDeviceFromInfo(Infos[Index], Device.Put())))
                                List->push_back(Device);
                        }
                    }
                }
                return rt::MakeAs<wfc::IVectorView<wdi::PointerDevice *>>(new (std::nothrow) DeviceView(std::move(List)), Devices);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }
    };
}

HRESULT
CwCreatePointerPoint(
    _In_ const CW_POINTER_SAMPLE &Sample,
    _Outptr_ wui::IPointerPoint **Point) noexcept
{
    CW_INPUT_TRANSFORM Input;

    CurrentTransform(Sample.PointerId, &Input);
    return rt::MakeAs<wui::IPointerPoint>(new (std::nothrow) PointerPoint(Sample, Input), Point);
}

HRESULT
CwPointerPointSample(
    _In_ wui::IPointerPoint *Point,
    _Out_ CW_POINTER_SAMPLE *Sample) noexcept
{
    rt::ComPtr<ICwPointerSample> Source;

    *Sample = {};
    if (!Point)
        return E_INVALIDARG;
    const HRESULT Status = Point->QueryInterface(__uuidof(ICwPointerSample), Source.PutVoid());
    if (FAILED(Status))
        return E_INVALIDARG;
    Source->GetSample(Sample);
    return S_OK;
}

HRESULT
CwPointerPointTransform(
    _In_ wui::IPointerPoint *Point,
    _Outptr_result_maybenull_ wui::IPointerPointTransform **Transform) noexcept
{
    rt::ComPtr<ICwPointerSample> Source;

    *Transform = nullptr;
    if (!Point)
        return E_INVALIDARG;
    const HRESULT Status = Point->QueryInterface(__uuidof(ICwPointerSample), Source.PutVoid());
    if (FAILED(Status))
        return E_INVALIDARG;
    Source->GetTransform(Transform);
    return S_OK;
}

HRESULT
CwTransformPoint(
    _In_ wui::IPointerPointTransform *Transform,
    _In_ wf::Point Point,
    _Inout_ wf::Point *Result) noexcept
{
    wf::Point Mapped = {};
    boolean Done = FALSE;

    const HRESULT Status = Transform->TryTransform(Point, &Mapped, &Done);
    if (FAILED(Status) || !Done)
    {
        RoOriginateError(CW_E_TRANSFORM_FAILED, nullptr);
        return CW_E_TRANSFORM_FAILED;
    }
    *Result = Mapped;
    return S_OK;
}

void
CwRememberPointer(
    _In_ const CW_POINTER_SAMPLE &Sample) noexcept
{
    std::scoped_lock Lock(RememberedLock);
    for (CW_POINTER_SAMPLE &Entry : Remembered)
    {
        if (Entry.PointerId == Sample.PointerId)
        {
            Entry = Sample;
            return;
        }
    }
    try
    {
        Remembered.push_back(Sample);
    }
    catch (...)
    {
    }
}

HRESULT
CwCreatePointerVector(
    _In_ std::span<wui::IPointerPoint *const> Points,
    _Outptr_ wfc::IVector<wui::PointerPoint *> **Vector) noexcept
{
    auto Created = rt::Adopt(new (std::nothrow) PointVector());
    if (!Created)
        return E_OUTOFMEMORY;
    const HRESULT Status = Created->Fill(Points);
    if (FAILED(Status))
        return Status;
    *Vector = Created.Detach();
    return S_OK;
}

HRESULT
CwCreatePointerDevice(
    _In_ wdi::PointerDeviceType Type,
    _In_opt_ HANDLE Device,
    _Outptr_ wdi::IPointerDevice **Result) noexcept
{
    auto GetDevice = (PFN_GET_POINTER_DEVICE)User32Export("GetPointerDevice");
    CW_POINTER_DEVICE_INFO Info = {};

    *Result = nullptr;
    if (Type == wdi::PointerDeviceType_Mouse || !Device || !GetDevice || !GetDevice(Device, &Info))
        return CreateMouseDevice(Result);
    return CreateDeviceFromInfo(Info, Result);
}

HRESULT
CwCreatePointerPointFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PointerPointStatics>(Factory);
}

HRESULT
CwCreatePointerDeviceFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PointerDeviceStatics>(Factory);
}
