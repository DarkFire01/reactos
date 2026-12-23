/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Read only controller lists handed out by the statics
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "gaminginput.hpp"

namespace
{
    /* Runtime class names of each list and its iterator */
    template <class T>
    struct ListNames;

#define GI_LIST_NAMES(Type, Text) \
    template <> \
    struct ListNames<Type> \
    { \
        static constexpr const wchar_t *View = L"Windows.Foundation.Collections.IVectorView`1<" Text L">"; \
        static constexpr const wchar_t *Iterator = L"Windows.Foundation.Collections.IIterator`1<" Text L">"; \
    };

    GI_LIST_NAMES(wgi::RawGameController, L"Windows.Gaming.Input.RawGameController")
    GI_LIST_NAMES(wgi::Gamepad, L"Windows.Gaming.Input.Gamepad")
    GI_LIST_NAMES(wgi::UINavigationController, L"Windows.Gaming.Input.UINavigationController")
    GI_LIST_NAMES(wgi::ArcadeStick, L"Windows.Gaming.Input.ArcadeStick")
    GI_LIST_NAMES(wgi::FlightStick, L"Windows.Gaming.Input.FlightStick")
    GI_LIST_NAMES(wgi::RacingWheel, L"Windows.Gaming.Input.RacingWheel")
    GI_LIST_NAMES(wgf::ForceFeedbackMotor, L"Windows.Gaming.Input.ForceFeedback.ForceFeedbackMotor")
    GI_LIST_NAMES(wdh::SimpleHapticsController, L"Windows.Devices.Haptics.SimpleHapticsController")

#undef GI_LIST_NAMES

    template <class I>
    using ItemList = std::vector<rt::ComPtr<I>>;

    /*
     * The lists never change once made; a change in devices makes a new list. A position at or past
     * the end is out of bounds even for GetMany, as on Windows.
     */
    template <class T, class I>
    HRESULT
    CopyItems(
        _In_ const ItemList<I> &Items,
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) I **Out,
        _Out_ UINT32 *Actual) noexcept
    {
        if (!Actual || (Capacity && !Out))
            return E_POINTER;
        *Actual = 0;
        if (Start >= Items.size())
            return E_BOUNDS;

        for (UINT32 Index = Start; Index < Items.size() && *Actual < Capacity; Index++)
            Items[Index].CopyTo(&Out[(*Actual)++]);
        return S_OK;
    }

    template <class T, class I>
    class ListIterator final : public rt::Object<ListIterator<T, I>, wfc::IIterator<T *>>
    {
    public:
        static const wchar_t *ClassName() { return ListNames<T>::Iterator; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = { __uuidof(wfc::IIterator<T *>), __uuidof(IWeakReferenceSource) };
            return List;
        }

        explicit ListIterator(
            std::shared_ptr<const ItemList<I>> Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        get_Current(
            I **Current) override
        {
            if (!Current)
                return E_POINTER;
            if (m_Index >= m_Items->size())
            {
                *Current = nullptr;
                return E_BOUNDS;
            }
            return (*m_Items)[m_Index].CopyTo(Current);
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

        /* Windows reads from the current position without moving it */
        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            I **Items,
            UINT32 *Actual) override
        {
            return CopyItems<T, I>(*m_Items, m_Index, Capacity, Items, Actual);
        }

    private:
        std::shared_ptr<const ItemList<I>> m_Items;
        UINT32 m_Index = 0;
    };

    template <class T, class I>
    class ListView final : public rt::Object<ListView<T, I>, wfc::IIterable<T *>, wfc::IVectorView<T *>>
    {
    public:
        static const wchar_t *ClassName() { return ListNames<T>::View; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = { __uuidof(wfc::IIterable<T *>), __uuidof(IWeakReferenceSource), __uuidof(wfc::IVectorView<T *>) };
            return List;
        }

        explicit ListView(
            std::shared_ptr<const ItemList<I>> Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        First(
            wfc::IIterator<T *> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<T *>>(new (std::nothrow) ListIterator<T, I>(m_Items), Iterator);
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            I **Item) override
        {
            if (!Item)
                return E_POINTER;
            if (Index >= m_Items->size())
            {
                *Item = nullptr;
                return E_BOUNDS;
            }
            return (*m_Items)[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_Items->size());
            return S_OK;
        }

        /* Compares interface pointers only, without asking for identity */
        STDMETHODIMP
        IndexOf(
            I *Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_Items->size(); Position++)
            {
                if ((*m_Items)[Position].Get() == Value)
                {
                    *Index = static_cast<UINT32>(Position);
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
            I **Items,
            UINT32 *Actual) override
        {
            return CopyItems<T, I>(*m_Items, Start, Capacity, Items, Actual);
        }

    private:
        std::shared_ptr<const ItemList<I>> m_Items;
    };

    template <class T, class I>
    HRESULT
    MakeView(
        _In_ std::span<const rt::ComPtr<IInspectable>> Items,
        _Outptr_ IInspectable **View) noexcept
    {
        *View = nullptr;
        try
        {
            auto List = std::make_shared<ItemList<I>>();
            List->reserve(Items.size());
            for (const rt::ComPtr<IInspectable> &Item : Items)
            {
                rt::ComPtr<I> Typed;
                const HRESULT Status = Item.As(Typed);
                if (FAILED(Status))
                    return Status;
                List->push_back(std::move(Typed));
            }
            return rt::MakeAs<IInspectable>(new (std::nothrow) ListView<T, I>(std::move(List)), View);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }
}

HRESULT
GiCreateView(
    _In_ GI_KIND Kind,
    _In_ std::span<const rt::ComPtr<IInspectable>> Items,
    _Outptr_ IInspectable **View) noexcept
{
    switch (Kind)
    {
        case GiKindRaw:
            return MakeView<wgi::RawGameController, wgi::IRawGameController>(Items, View);
        case GiKindGamepad:
            return MakeView<wgi::Gamepad, wgi::IGamepad>(Items, View);
        case GiKindNavigation:
            return MakeView<wgi::UINavigationController, wgi::IUINavigationController>(Items, View);
        case GiKindArcadeStick:
            return MakeView<wgi::ArcadeStick, wgi::IArcadeStick>(Items, View);
        case GiKindFlightStick:
            return MakeView<wgi::FlightStick, wgi::IFlightStick>(Items, View);
        case GiKindRacingWheel:
            return MakeView<wgi::RacingWheel, wgi::IRacingWheel>(Items, View);
        default:
            *View = nullptr;
            return E_INVALIDARG;
    }
}

HRESULT
GiCreateEmptyMotors(
    _Outptr_ wfc::IVectorView<wgf::ForceFeedbackMotor *> **View) noexcept
{
    rt::ComPtr<IInspectable> Made;
    HRESULT Status = MakeView<wgf::ForceFeedbackMotor, wgf::IForceFeedbackMotor>({}, Made.Put());
    if (FAILED(Status))
        return Status;
    return Made->QueryInterface(__uuidof(wfc::IVectorView<wgf::ForceFeedbackMotor *>), reinterpret_cast<void **>(View));
}

HRESULT
GiCreateEmptyHaptics(
    _Outptr_ wfc::IVectorView<wdh::SimpleHapticsController *> **View) noexcept
{
    rt::ComPtr<IInspectable> Made;
    HRESULT Status = MakeView<wdh::SimpleHapticsController, wdh::ISimpleHapticsController>({}, Made.Put());
    if (FAILED(Status))
        return Status;
    return Made->QueryInterface(__uuidof(wfc::IVectorView<wdh::SimpleHapticsController *>), reinterpret_cast<void **>(View));
}
