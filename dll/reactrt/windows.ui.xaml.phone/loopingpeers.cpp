/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Automation peers of the looping selector and the picker flyout presenters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <map>
#include "phone.hpp"

namespace phone
{
    namespace
    {
        constexpr PCWSTR PeerClass = L"Windows.UI.Xaml.Automation.Peers.AutomationPeer";
        constexpr PCWSTR FrameworkPeerClass = L"Windows.UI.Xaml.Automation.Peers.FrameworkElementAutomationPeer";
        constexpr PCWSTR PropertiesClass = L"Windows.UI.Xaml.Automation.AutomationProperties";

        /* UIA_E_INVALIDOPERATION */
        constexpr HRESULT UiaInvalidOperation = static_cast<HRESULT>(0x80131509L);

        HRESULT
        AutomationListenerExists(
            _In_ wuxap::AutomationEvents Event,
            _Out_ boolean *Exists)
        {
            *Exists = FALSE;
            rt::ComPtr<wuxap::IAutomationPeerStatics> Statics;
            const HRESULT Status = GetStatics(PeerClass, Statics);
            return FAILED(Status) ? Status : Statics->ListenerExists(Event, Exists);
        }

        HRESULT
        SelfAsInspectable(
            _In_ IInspectable *Outer,
            _COM_Outptr_ IInspectable **Result)
        {
            return Outer->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Result));
        }

        HRESULT
        ProviderFromPeer(
            _In_ IInspectable *Self,
            _In_ wuxap::IAutomationPeer *Peer,
            _COM_Outptr_result_maybenull_ wuxap::RawProvider **Provider)
        {
            rt::ComPtr<wuxap::IAutomationPeerProtected> Protected;
            const HRESULT Status = Self->QueryInterface(__uuidof(wuxap::IAutomationPeerProtected), Protected.PutVoid());
            return FAILED(Status) ? Status : Protected->ProviderFromPeer(Peer, Provider);
        }

        /* Properties FindItemByProperty can search on */
        enum class SearchProperty
        {
            Any,
            Name,
            IsSelected,
            Other
        };

        HRESULT
        ClassifySearchProperty(
            _In_opt_ wuxa::IAutomationProperty *Property,
            _Out_ SearchProperty *Kind)
        {
            *Kind = SearchProperty::Any;
            if (!Property)
                return S_OK;

            rt::ComPtr<wuxa::IAutomationElementIdentifiersStatics> Element;
            rt::ComPtr<wuxa::IAutomationProperty> Name;
            HRESULT Status = GetStatics(L"Windows.UI.Xaml.Automation.AutomationElementIdentifiers", Element);
            if (SUCCEEDED(Status))
                Status = Element->get_NameProperty(Name.Put());
            if (FAILED(Status))
                return Status;
            if (Name.Get() == Property)
            {
                *Kind = SearchProperty::Name;
                return S_OK;
            }

            rt::ComPtr<wuxa::ISelectionItemPatternIdentifiersStatics> Selection;
            rt::ComPtr<wuxa::IAutomationProperty> Selected;
            Status = GetStatics(L"Windows.UI.Xaml.Automation.SelectionItemPatternIdentifiers", Selection);
            if (SUCCEEDED(Status))
                Status = Selection->get_IsSelectedProperty(Selected.Put());
            if (FAILED(Status))
                return Status;
            *Kind = Selected.Get() == Property ? SearchProperty::IsSelected : SearchProperty::Other;
            return S_OK;
        }

        /* Text of a boxed number, flag, string or GUID, as a C++ stream would write it */
        HRESULT
        FormatBoxedValue(
            _In_ wf::IPropertyValue *Value,
            _In_ wf::PropertyType Type,
            _Outptr_result_maybenull_ HSTRING *Text)
        {
            WCHAR Buffer[64];
            int Length = 0;
            HRESULT Status = S_OK;

            switch (Type)
            {
                case wf::PropertyType_UInt8:
                {
                    BYTE Number = 0;
                    Status = Value->GetUInt8(&Number);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%u", static_cast<UINT32>(Number));
                    break;
                }
                case wf::PropertyType_Int16:
                {
                    INT16 Number = 0;
                    Status = Value->GetInt16(&Number);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%d", static_cast<INT32>(Number));
                    break;
                }
                case wf::PropertyType_UInt16:
                {
                    UINT16 Number = 0;
                    Status = Value->GetUInt16(&Number);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%u", static_cast<UINT32>(Number));
                    break;
                }
                case wf::PropertyType_Char16:
                {
                    /* Written as its code, not as a character */
                    WCHAR Character = 0;
                    Status = Value->GetChar16(&Character);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%u", static_cast<UINT32>(Character));
                    break;
                }
                case wf::PropertyType_Int32:
                {
                    INT32 Number = 0;
                    Status = Value->GetInt32(&Number);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%d", Number);
                    break;
                }
                case wf::PropertyType_UInt32:
                {
                    UINT32 Number = 0;
                    Status = Value->GetUInt32(&Number);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%u", Number);
                    break;
                }
                case wf::PropertyType_Int64:
                {
                    INT64 Number = 0;
                    Status = Value->GetInt64(&Number);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%lld", Number);
                    break;
                }
                case wf::PropertyType_UInt64:
                {
                    UINT64 Number = 0;
                    Status = Value->GetUInt64(&Number);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%llu", Number);
                    break;
                }
                case wf::PropertyType_Single:
                {
                    FLOAT Number = 0.0f;
                    Status = Value->GetSingle(&Number);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%g", static_cast<DOUBLE>(Number));
                    break;
                }
                case wf::PropertyType_Double:
                {
                    DOUBLE Number = 0.0;
                    Status = Value->GetDouble(&Number);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%g", Number);
                    break;
                }
                case wf::PropertyType_Boolean:
                {
                    boolean Flag = FALSE;
                    Status = Value->GetBoolean(&Flag);
                    Length = swprintf_s(Buffer, _countof(Buffer), L"%d", Flag ? 1 : 0);
                    break;
                }
                case wf::PropertyType_String:
                    return Value->GetString(Text);
                case wf::PropertyType_Guid:
                {
                    GUID Id{};
                    Status = Value->GetGuid(&Id);
                    if (FAILED(Status))
                        return Status;

                    /* The count StringFromGUID2 returns takes in the terminator, and so does the text */
                    Length = StringFromGUID2(Id, Buffer, ARRAYSIZE(Buffer));
                    break;
                }
                default:
                    return E_FAIL;
            }

            if (FAILED(Status))
                return Status;
            if (Length < 0)
                return E_FAIL;
            return WindowsCreateString(Buffer, static_cast<UINT32>(Length), Text);
        }

        /* Children of the selector peer, handed to XAML */
        class PeerVector final
            : public rt::Object<PeerVector, wuxap::PeerList, wuxap::PeerView, wfc::IIterable<wuxap::AutomationPeer *>>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVector`1<Windows.UI.Xaml.Automation.Peers.AutomationPeer>"; }

            STDMETHODIMP
            GetAt(
                _In_ UINT32 Index,
                _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Peer) override
            {
                if (!Peer)
                    return E_POINTER;
                *Peer = nullptr;
                if (Index >= m_Peers.size())
                    return E_BOUNDS;
                return m_Peers[Index].CopyTo(Peer);
            }

            STDMETHODIMP
            get_Size(
                _Out_ UINT32 *Size) override
            {
                if (!Size)
                    return E_POINTER;
                *Size = static_cast<UINT32>(m_Peers.size());
                return S_OK;
            }

            STDMETHODIMP
            GetView(
                _COM_Outptr_ wuxap::PeerView **View) override
            {
                if (!View)
                    return E_POINTER;
                *View = static_cast<wuxap::PeerView *>(this);
                AddRef();
                return S_OK;
            }

            STDMETHODIMP
            IndexOf(
                _In_opt_ wuxap::IAutomationPeer *Peer,
                _Out_ UINT32 *Index,
                _Out_ boolean *Found) override
            {
                if (!Index || !Found)
                    return E_POINTER;
                *Index = 0;
                *Found = FALSE;
                for (size_t Position = 0; Position < m_Peers.size(); Position++)
                {
                    if (m_Peers[Position].Get() == Peer)
                    {
                        *Index = static_cast<UINT32>(Position);
                        *Found = TRUE;
                        break;
                    }
                }
                return S_OK;
            }

            STDMETHODIMP
            SetAt(
                _In_ UINT32 Index,
                _In_opt_ wuxap::IAutomationPeer *Peer) override
            {
                if (Index >= m_Peers.size())
                    return E_BOUNDS;
                m_Peers[Index] = Peer;
                return S_OK;
            }

            STDMETHODIMP
            InsertAt(
                _In_ UINT32 Index,
                _In_opt_ wuxap::IAutomationPeer *Peer) override
            {
                if (Index > m_Peers.size())
                    return E_BOUNDS;
                try
                {
                    m_Peers.insert(m_Peers.begin() + Index, rt::ComPtr<wuxap::IAutomationPeer>(Peer));
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                return S_OK;
            }

            STDMETHODIMP
            RemoveAt(
                _In_ UINT32 Index) override
            {
                if (Index >= m_Peers.size())
                    return E_BOUNDS;
                m_Peers.erase(m_Peers.begin() + Index);
                return S_OK;
            }

            STDMETHODIMP
            Append(
                _In_opt_ wuxap::IAutomationPeer *Peer) override
            {
                return InsertAt(static_cast<UINT32>(m_Peers.size()), Peer);
            }

            STDMETHODIMP
            RemoveAtEnd() override
            {
                if (m_Peers.empty())
                    return E_BOUNDS;
                m_Peers.pop_back();
                return S_OK;
            }

            STDMETHODIMP
            Clear() override
            {
                m_Peers.clear();
                return S_OK;
            }

            STDMETHODIMP
            GetMany(
                _In_ UINT32 Start,
                _In_ UINT32 Capacity,
                _Out_writes_to_(Capacity, *Actual) wuxap::IAutomationPeer **Peers,
                _Out_ UINT32 *Actual) override
            {
                if (!Actual || (Capacity && !Peers))
                    return E_POINTER;
                *Actual = 0;
                if (Start > m_Peers.size())
                    return E_BOUNDS;

                UINT32 Copied = 0;
                for (size_t Position = Start; Position < m_Peers.size() && Copied < Capacity; Position++)
                    m_Peers[Position].CopyTo(&Peers[Copied++]);
                *Actual = Copied;
                return S_OK;
            }

            STDMETHODIMP
            ReplaceAll(
                _In_ UINT32 Count,
                _In_reads_(Count) wuxap::IAutomationPeer **Peers) override
            {
                if (Count && !Peers)
                    return E_POINTER;
                try
                {
                    m_Peers.assign(Peers, Peers + Count);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                return S_OK;
            }

            STDMETHODIMP First(_COM_Outptr_ wfc::IIterator<wuxap::AutomationPeer *> **Iterator) override;

            const std::vector<rt::ComPtr<wuxap::IAutomationPeer>> &Peers() const noexcept { return m_Peers; }

        private:
            std::vector<rt::ComPtr<wuxap::IAutomationPeer>> m_Peers;
        };

        class PeerIterator final : public rt::Object<PeerIterator, wfc::IIterator<wuxap::AutomationPeer *>>
        {
        public:
            explicit PeerIterator(
                _In_ PeerVector *Owner) noexcept : m_Owner(Owner)
            {
            }

            static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.UI.Xaml.Automation.Peers.AutomationPeer>"; }

            STDMETHODIMP
            get_Current(
                _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Current) override
            {
                if (!Current)
                    return E_POINTER;
                *Current = nullptr;
                if (m_Index >= m_Owner->Peers().size())
                    return E_BOUNDS;
                return m_Owner->Peers()[m_Index].CopyTo(Current);
            }

            STDMETHODIMP
            get_HasCurrent(
                _Out_ boolean *HasCurrent) override
            {
                if (!HasCurrent)
                    return E_POINTER;
                *HasCurrent = m_Index < m_Owner->Peers().size();
                return S_OK;
            }

            STDMETHODIMP
            MoveNext(
                _Out_ boolean *HasCurrent) override
            {
                if (!HasCurrent)
                    return E_POINTER;
                if (m_Index < m_Owner->Peers().size())
                    m_Index++;
                *HasCurrent = m_Index < m_Owner->Peers().size();
                return S_OK;
            }

            STDMETHODIMP
            GetMany(
                _In_ UINT32 Capacity,
                _Out_writes_to_(Capacity, *Actual) wuxap::IAutomationPeer **Peers,
                _Out_ UINT32 *Actual) override
            {
                if (!Actual || (Capacity && !Peers))
                    return E_POINTER;
                UINT32 Copied = 0;
                while (Copied < Capacity && m_Index < m_Owner->Peers().size())
                    m_Owner->Peers()[m_Index++].CopyTo(&Peers[Copied++]);
                *Actual = Copied;
                return S_OK;
            }

        private:
            rt::ComPtr<PeerVector> m_Owner;
            size_t m_Index = 0;
        };

        STDMETHODIMP
        PeerVector::First(
            _COM_Outptr_ wfc::IIterator<wuxap::AutomationPeer *> **Iterator)
        {
            if (!Iterator)
                return E_POINTER;
            *Iterator = nullptr;
            return rt::MakeAs<wfc::IIterator<wuxap::AutomationPeer *>>(new (std::nothrow) PeerIterator(this), Iterator);
        }

        /* A peer built on FrameworkElementAutomationPeer for the element it describes */
        template <class Derived, class... Interfaces>
        class OwnedPeer : public Composable<Derived, Interfaces...>
        {
        public:
            template <class Interface>
            HRESULT
            GetOwner(
                _Out_ rt::ComPtr<Interface> &Owner)
            {
                Owner.Reset();

                auto Peer = this->template Base<wuxap::IFrameworkElementAutomationPeer>();
                if (!Peer)
                    return E_NOINTERFACE;

                rt::ComPtr<wux::IUIElement> Element;
                const HRESULT Status = Peer->get_Owner(Element.Put());
                if (FAILED(Status) || !Element)
                    return Status;
                return Element.As(Owner);
            }

        protected:
            HRESULT
            ComposeForOwner(
                _In_opt_ IInspectable *Owner)
            {
                if (!Owner)
                {
                    RoOriginateError(E_INVALIDARG, rt::StringReference(L"pOwner").Get());
                    return E_INVALIDARG;
                }

                rt::ComPtr<wux::IFrameworkElement> Element;
                rt::ComPtr<wuxap::IFrameworkElementAutomationPeerFactory> Factory;
                HRESULT Status = GetStatics(FrameworkPeerClass, Factory);
                if (SUCCEEDED(Status))
                    Status = Owner->QueryInterface(__uuidof(wux::IFrameworkElement), Element.PutVoid());
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxap::IFrameworkElementAutomationPeer> Instance;
                Status = Factory->CreateInstanceWithOwner(Element.Get(), this->Outer(), this->m_Base.Put(), Instance.Put());
                if (FAILED(Status))
                    return Status;
                return this->m_Base ? S_OK : E_UNEXPECTED;
            }
        };

        class LoopingSelectorItemDataAutomationPeer;

        /* The column as a list: its rows are data peers that stay put while the containers are recycled */
        class LoopingSelectorAutomationPeer final
            : public OwnedPeer<LoopingSelectorAutomationPeer,
                               wuxap::ILoopingSelectorAutomationPeer,
                               wuxapr::IExpandCollapseProvider,
                               wuxapr::IItemContainerProvider,
                               wuxapr::IScrollProvider,
                               wuxapr::ISelectionProvider,
                               AutomationPeerOverrides<LoopingSelectorAutomationPeer>>
        {
        public:
            explicit LoopingSelectorAutomationPeer(
                _In_ wuxcp::ILoopingSelector *Owner) noexcept : m_PendingOwner(Owner)
            {
            }

            ~LoopingSelectorAutomationPeer()
            {
                ClearPeerMap();
            }

            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Automation.Peers.LoopingSelectorAutomationPeer"; }

            HRESULT
            Initialize()
            {
                const HRESULT Status = ComposeForOwner(m_PendingOwner);
                m_PendingOwner = nullptr;
                return Status;
            }

            void
            ClearPeerMap()
            {
                m_DataPeers.clear();
            }

            HRESULT GetDataAutomationPeerForItem(_In_ IInspectable *Item, _Out_ rt::ComPtr<LoopingSelectorItemDataAutomationPeer> &Peer);

            HRESULT
            GetContainerAutomationPeerForItem(
                _In_opt_ IInspectable *Item,
                _Out_ rt::ComPtr<wuxap::ILoopingSelectorItemAutomationPeer> &Peer)
            {
                Peer.Reset();

                rt::ComPtr<wuxcp::ILoopingSelector> Owner;
                const HRESULT Status = GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;
                return SelectorAutomationFrom(Owner.Get())->AutomationGetContainerPeer(Item, Peer.Put());
            }

            /* IAutomationPeerOverrides */

            STDMETHODIMP
            GetPatternCore(
                _In_ wuxap::PatternInterface Pattern,
                _COM_Outptr_result_maybenull_ IInspectable **Result) override
            {
                bool Own = false;
                switch (Pattern)
                {
                    case wuxap::PatternInterface_Selection:
                    case wuxap::PatternInterface_Scroll:
                    case wuxap::PatternInterface_ItemContainer:
                        Own = true;
                        break;
                    case wuxap::PatternInterface_ExpandCollapse:
                        Own = IsLegacyApp();
                        break;
                    default:
                        break;
                }
                if (Own)
                    return SelfAsInspectable(Outer(), Result);
                return AutomationPeerOverrides::GetPatternCore(Pattern, Result);
            }

            STDMETHODIMP
            GetAutomationControlTypeCore(
                _Out_ wuxap::AutomationControlType *Result) override
            {
                *Result = wuxap::AutomationControlType_List;
                return S_OK;
            }

            STDMETHODIMP
            GetClassNameCore(
                _Out_ HSTRING *Result) override
            {
                return rt::MakeString(L"LoopingSelector", Result);
            }

            STDMETHODIMP GetChildrenCore(_COM_Outptr_result_maybenull_ wuxap::PeerList **Result) override;

            /* IExpandCollapseProvider */

            STDMETHODIMP
            get_ExpandCollapseState(
                _Out_ wuxa::ExpandCollapseState *Value) override
            {
                *Value = wuxa::ExpandCollapseState_Collapsed;

                rt::ComPtr<wuxcp::ILoopingSelector> Owner;
                const HRESULT Status = GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;
                if (!SelectorAutomationFrom(Owner.Get())->AutomationIsCollapsed())
                    *Value = wuxa::ExpandCollapseState_Expanded;
                return S_OK;
            }

            STDMETHODIMP
            Collapse() override
            {
                return ToggleWhenCollapsed(false);
            }

            STDMETHODIMP
            Expand() override
            {
                return ToggleWhenCollapsed(true);
            }

            /* IItemContainerProvider */

            STDMETHODIMP FindItemByProperty(_In_opt_ wuxap::RawProvider *StartAfter, _In_opt_ wuxa::IAutomationProperty *Property, _In_opt_ IInspectable *Value, _COM_Outptr_result_maybenull_ wuxap::RawProvider **Result) override;

            /* IScrollProvider */

            STDMETHODIMP
            get_HorizontallyScrollable(
                _Out_ boolean *Value) override
            {
                *Value = FALSE;
                return S_OK;
            }

            STDMETHODIMP
            get_HorizontalScrollPercent(
                _Out_ DOUBLE *Value) override
            {
                *Value = -1.0;
                return S_OK;
            }

            STDMETHODIMP
            get_HorizontalViewSize(
                _Out_ DOUBLE *Value) override
            {
                *Value = 100.0;
                return S_OK;
            }

            STDMETHODIMP
            get_VerticallyScrollable(
                _Out_ boolean *Value) override
            {
                rt::ComPtr<wuxcp::ILoopingSelector> Owner;
                const HRESULT Status = GetOwner(Owner);
                if (FAILED(Status))
                    return Status;
                *Value = Owner && SelectorAutomationFrom(Owner.Get())->AutomationItemCount() != 0;
                return S_OK;
            }

            STDMETHODIMP
            get_VerticalScrollPercent(
                _Out_ DOUBLE *Value) override
            {
                return WithOwner([Value](LoopingSelectorAutomation *Selector) { return Selector->AutomationGetScrollPercent(Value); });
            }

            STDMETHODIMP
            get_VerticalViewSize(
                _Out_ DOUBLE *Value) override
            {
                return WithOwner([Value](LoopingSelectorAutomation *Selector) { return Selector->AutomationGetScrollViewSize(Value); });
            }

            STDMETHODIMP
            Scroll(
                _In_ wuxa::ScrollAmount Horizontal,
                _In_ wuxa::ScrollAmount Vertical) override
            {
                UNREFERENCED_PARAMETER(Horizontal);
                return WithOwner([Vertical](LoopingSelectorAutomation *Selector) { return Selector->AutomationScroll(Vertical); });
            }

            STDMETHODIMP
            SetScrollPercent(
                _In_ DOUBLE Horizontal,
                _In_ DOUBLE Vertical) override
            {
                UNREFERENCED_PARAMETER(Horizontal);
                return WithOwner([Vertical](LoopingSelectorAutomation *Selector) { return Selector->AutomationSetScrollPercent(Vertical); });
            }

            /* ISelectionProvider */

            STDMETHODIMP
            get_CanSelectMultiple(
                _Out_ boolean *Value) override
            {
                *Value = FALSE;
                return S_OK;
            }

            STDMETHODIMP
            get_IsSelectionRequired(
                _Out_ boolean *Value) override
            {
                *Value = TRUE;
                return S_OK;
            }

            STDMETHODIMP
            GetSelection(
                _Out_ UINT32 *Count,
                _Outptr_result_buffer_maybenull_(*Count) wuxap::RawProvider ***Result) override
            {
                *Count = 0;
                *Result = nullptr;

                rt::ComPtr<wuxcp::ILoopingSelector> Owner;
                rt::ComPtr<wuxap::IAutomationPeer> Selected;
                HRESULT Status = GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;
                Status = SelectorAutomationFrom(Owner.Get())->AutomationTryGetSelectionPeer(Selected.Put());
                if (FAILED(Status) || !Selected)
                    return Status;

                rt::ComPtr<wuxap::RawProvider> Provider;
                Status = ProviderFromPeer(Outer(), Selected.Get(), Provider.Put());
                if (FAILED(Status))
                    return Status;

                wuxap::RawProvider **List = nullptr;
                List = static_cast<wuxap::RawProvider **>(CoTaskMemAlloc(sizeof(*List)));
                if (List)
                {
                    List[0] = Provider.Detach();
                    *Result = List;
                    *Count = 1;
                }
                return S_OK;
            }

        private:
            template <class Action>
            HRESULT
            WithOwner(
                _In_ Action &&Call)
            {
                rt::ComPtr<wuxcp::ILoopingSelector> Owner;
                const HRESULT Status = GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;
                return Call(SelectorAutomationFrom(Owner.Get()));
            }

            /* Expand toggles only a collapsed column and Collapse only an expanded one */
            HRESULT
            ToggleWhenCollapsed(
                _In_ bool Collapsed)
            {
                return WithOwner([Collapsed](LoopingSelectorAutomation *Selector) -> HRESULT {
                    if (Selector->AutomationIsCollapsed() != Collapsed)
                        return S_OK;
                    return Selector->AutomationToggleExpanded();
                });
            }

            HRESULT FindStartIndex(_In_opt_ wuxap::RawProvider *StartAfter, _In_ wfc::IVector<IInspectable *> *Items, _Out_ INT32 *Start);

            wuxcp::ILoopingSelector *m_PendingOwner;
            std::map<IInspectable *, rt::ComPtr<LoopingSelectorItemDataAutomationPeer>> m_DataPeers;
        };

        /*
         * Peer of one item of the column whether or not a row shows it. Everything a UIA client asks
         * goes to the peer of the row showing the item, which is realized on demand.
         */
        class LoopingSelectorItemDataAutomationPeer final
            : public Composable<LoopingSelectorItemDataAutomationPeer,
                                wuxap::ILoopingSelectorItemDataAutomationPeer,
                                wuxapr::IVirtualizedItemProvider,
                                AutomationPeerOverrides<LoopingSelectorItemDataAutomationPeer>,
                                wuxap::IAutomationPeerOverrides2,
                                wuxap::IAutomationPeerOverrides3,
                                wuxap::IAutomationPeerOverrides4>
        {
        public:
            LoopingSelectorItemDataAutomationPeer(
                _In_ IInspectable *Item,
                _In_ wuxap::ILoopingSelectorAutomationPeer *Parent) noexcept : m_Item(Item), m_PendingParent(Parent)
            {
            }

            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Automation.Peers.LoopingSelectorItemDataAutomationPeer"; }

            HRESULT
            Initialize()
            {
                HRESULT Status = ComposeBase<wuxap::IAutomationPeerFactory, wuxap::IAutomationPeer>(PeerClass);
                if (SUCCEEDED(Status))
                    Status = SetParent(m_PendingParent);
                m_PendingParent = nullptr;
                return Status;
            }

            IInspectable *Item() const noexcept { return m_Item.Get(); }

            void
            SetIndex(
                _In_ INT32 Index) noexcept
            {
                m_Index = Index;
            }

            /* IVirtualizedItemProvider */

            STDMETHODIMP
            Realize() override
            {
                rt::ComPtr<wuxap::ILoopingSelectorAutomationPeer> Parent;
                HRESULT Status = ResolveParent(Parent);
                if (FAILED(Status) || !Parent || !m_Item)
                    return Status;

                rt::ComPtr<wuxcp::ILoopingSelector> Owner;
                Status = static_cast<LoopingSelectorAutomationPeer *>(Parent.Get())->GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;
                return SelectorAutomationFrom(Owner.Get())->AutomationRealizeItem(static_cast<UINT32>(m_Index));
            }

            /* IAutomationPeerOverrides */

            STDMETHODIMP
            GetPatternCore(
                _In_ wuxap::PatternInterface Pattern,
                _COM_Outptr_result_maybenull_ IInspectable **Result) override
            {
                if (Pattern == wuxap::PatternInterface_VirtualizedItem)
                    return SelfAsInspectable(Outer(), Result);

                rt::ComPtr<wuxap::IAutomationPeer> Container;
                const HRESULT Status = GetContainerAutomationPeer(Container);
                if (FAILED(Status))
                    return Status;
                if (Container)
                    return Container->GetPattern(Pattern, Result);
                return AutomationPeerOverrides::GetPatternCore(Pattern, Result);
            }

            STDMETHODIMP
            GetNameCore(
                _Out_ HSTRING *Result) override
            {
                return GetAutomationPlainText(m_Item.Get(), Result);
            }

            STDMETHODIMP GetAcceleratorKeyCore(_Out_ HSTRING *Result) override { return Ask(&wuxap::IAutomationPeer::GetAcceleratorKey, Result); }
            STDMETHODIMP GetAccessKeyCore(_Out_ HSTRING *Result) override { return Ask(&wuxap::IAutomationPeer::GetAccessKey, Result); }
            STDMETHODIMP GetAutomationIdCore(_Out_ HSTRING *Result) override { return Ask(&wuxap::IAutomationPeer::GetAutomationId, Result); }
            STDMETHODIMP GetBoundingRectangleCore(_Out_ wf::Rect *Result) override { return Ask(&wuxap::IAutomationPeer::GetBoundingRectangle, Result); }
            STDMETHODIMP GetClassNameCore(_Out_ HSTRING *Result) override { return Ask(&wuxap::IAutomationPeer::GetClassName, Result); }
            STDMETHODIMP GetClickablePointCore(_Out_ wf::Point *Result) override { return Ask(&wuxap::IAutomationPeer::GetClickablePoint, Result); }
            STDMETHODIMP GetHelpTextCore(_Out_ HSTRING *Result) override { return Ask(&wuxap::IAutomationPeer::GetHelpText, Result); }
            STDMETHODIMP GetItemStatusCore(_Out_ HSTRING *Result) override { return Ask(&wuxap::IAutomationPeer::GetItemStatus, Result); }
            STDMETHODIMP GetItemTypeCore(_Out_ HSTRING *Result) override { return Ask(&wuxap::IAutomationPeer::GetItemType, Result); }
            STDMETHODIMP GetLabeledByCore(_COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override { return Ask(&wuxap::IAutomationPeer::GetLabeledBy, Result); }
            STDMETHODIMP GetLocalizedControlTypeCore(_Out_ HSTRING *Result) override { return Ask(&wuxap::IAutomationPeer::GetLocalizedControlType, Result); }
            STDMETHODIMP GetOrientationCore(_Out_ wuxap::AutomationOrientation *Result) override { return Ask(&wuxap::IAutomationPeer::GetOrientation, Result); }
            STDMETHODIMP GetLiveSettingCore(_Out_ wuxap::AutomationLiveSetting *Result) override { return Ask(&wuxap::IAutomationPeer::GetLiveSetting, Result); }
            STDMETHODIMP IsContentElementCore(_Out_ boolean *Result) override { return Ask(&wuxap::IAutomationPeer::IsContentElement, Result); }
            STDMETHODIMP IsControlElementCore(_Out_ boolean *Result) override { return Ask(&wuxap::IAutomationPeer::IsControlElement, Result); }
            STDMETHODIMP IsEnabledCore(_Out_ boolean *Result) override { return Ask(&wuxap::IAutomationPeer::IsEnabled, Result); }
            STDMETHODIMP IsKeyboardFocusableCore(_Out_ boolean *Result) override { return Ask(&wuxap::IAutomationPeer::IsKeyboardFocusable, Result); }
            STDMETHODIMP IsPasswordCore(_Out_ boolean *Result) override { return Ask(&wuxap::IAutomationPeer::IsPassword, Result); }
            STDMETHODIMP IsRequiredForFormCore(_Out_ boolean *Result) override { return Ask(&wuxap::IAutomationPeer::IsRequiredForForm, Result); }

            STDMETHODIMP
            GetAutomationControlTypeCore(
                _Out_ wuxap::AutomationControlType *Result) override
            {
                return Ask(&wuxap::IAutomationPeer::GetAutomationControlType, Result, wuxap::AutomationControlType_ListItem);
            }

            STDMETHODIMP
            GetChildrenCore(
                _COM_Outptr_result_maybenull_ wuxap::PeerList **Result) override
            {
                return Ask(&wuxap::IAutomationPeer::GetChildren, Result, static_cast<wuxap::PeerList *>(nullptr));
            }

            STDMETHODIMP
            HasKeyboardFocusCore(
                _Out_ boolean *Result) override
            {
                return Ask(&wuxap::IAutomationPeer::HasKeyboardFocus, Result, static_cast<boolean>(FALSE));
            }

            STDMETHODIMP
            IsOffscreenCore(
                _Out_ boolean *Result) override
            {
                return Ask(&wuxap::IAutomationPeer::IsOffscreen, Result, static_cast<boolean>(TRUE));
            }

            STDMETHODIMP
            SetFocusCore() override
            {
                rt::ComPtr<wuxap::IAutomationPeer> Container;
                const HRESULT Status = GetContainerAutomationPeer(Container);
                if (FAILED(Status) || !Container)
                    return Status;
                return Container->SetFocus();
            }

            /* IAutomationPeerOverrides2 */

            STDMETHODIMP
            ShowContextMenuCore() override
            {
                auto Default = Base<wuxap::IAutomationPeerOverrides2>();
                return Default ? Default->ShowContextMenuCore() : E_NOINTERFACE;
            }

            STDMETHODIMP
            GetControlledPeersCore(
                _COM_Outptr_result_maybenull_ wuxap::PeerView **Result) override
            {
                *Result = nullptr;
                return S_OK;
            }

            /* IAutomationPeerOverrides3 */

            STDMETHODIMP
            NavigateCore(
                _In_ wuxap::AutomationNavigationDirection Direction,
                _COM_Outptr_result_maybenull_ IInspectable **Result) override
            {
                auto Default = Base<wuxap::IAutomationPeerOverrides3>();
                return Default ? Default->NavigateCore(Direction, Result) : E_NOINTERFACE;
            }

            STDMETHODIMP
            GetElementFromPointCore(
                _In_ wf::Point Point,
                _COM_Outptr_result_maybenull_ IInspectable **Result) override
            {
                auto Default = Base<wuxap::IAutomationPeerOverrides3>();
                return Default ? Default->GetElementFromPointCore(Point, Result) : E_NOINTERFACE;
            }

            STDMETHODIMP
            GetFocusedElementCore(
                _COM_Outptr_result_maybenull_ IInspectable **Result) override
            {
                auto Default = Base<wuxap::IAutomationPeerOverrides3>();
                return Default ? Default->GetFocusedElementCore(Result) : E_NOINTERFACE;
            }

            STDMETHODIMP GetAnnotationsCore(_COM_Outptr_result_maybenull_ wuxap::AnnotationList **Result) override { return AskLater(&wuxap::IAutomationPeer3::GetAnnotations, Result); }
            STDMETHODIMP GetPositionInSetCore(_Out_ INT32 *Result) override { return AskLater(&wuxap::IAutomationPeer3::GetPositionInSet, Result); }
            STDMETHODIMP GetSizeOfSetCore(_Out_ INT32 *Result) override { return AskLater(&wuxap::IAutomationPeer3::GetSizeOfSet, Result); }
            STDMETHODIMP GetLevelCore(_Out_ INT32 *Result) override { return AskLater(&wuxap::IAutomationPeer3::GetLevel, Result); }

            /* IAutomationPeerOverrides4 */

            STDMETHODIMP GetLandmarkTypeCore(_Out_ wuxap::AutomationLandmarkType *Result) override { return AskLater(&wuxap::IAutomationPeer4::GetLandmarkType, Result); }
            STDMETHODIMP GetLocalizedLandmarkTypeCore(_Out_ HSTRING *Result) override { return AskLater(&wuxap::IAutomationPeer4::GetLocalizedLandmarkType, Result); }

        private:
            HRESULT
            ResolveParent(
                _Out_ rt::ComPtr<wuxap::ILoopingSelectorAutomationPeer> &Parent)
            {
                Parent.Reset();
                if (!m_Parent)
                    return S_OK;
                return m_Parent->Resolve(__uuidof(wuxap::ILoopingSelectorAutomationPeer), reinterpret_cast<IInspectable **>(Parent.Put()));
            }

            HRESULT
            SetParent(
                _In_opt_ wuxap::ILoopingSelectorAutomationPeer *Parent)
            {
                auto Peer = Self<wuxap::IAutomationPeer3>();
                if (!Peer)
                    return E_NOINTERFACE;

                m_Parent.Reset();
                if (!Parent)
                    return Peer->SetParent(nullptr);

                rt::ComPtr<IWeakReferenceSource> Source;
                rt::ComPtr<wuxap::IAutomationPeer> ParentPeer;
                HRESULT Status = Parent->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Source->GetWeakReference(m_Parent.Put());
                if (SUCCEEDED(Status))
                    Status = Parent->QueryInterface(__uuidof(wuxap::IAutomationPeer), ParentPeer.PutVoid());
                return FAILED(Status) ? Status : Peer->SetParent(ParentPeer.Get());
            }

            /* The peer of the row showing the item; the item is realized when no row shows it */
            HRESULT
            GetContainerAutomationPeer(
                _Out_ rt::ComPtr<wuxap::IAutomationPeer> &Container)
            {
                Container.Reset();

                rt::ComPtr<wuxap::ILoopingSelectorAutomationPeer> Parent;
                HRESULT Status = ResolveParent(Parent);
                if (FAILED(Status) || !Parent)
                    return Status;

                auto *Selector = static_cast<LoopingSelectorAutomationPeer *>(Parent.Get());
                rt::ComPtr<wuxap::ILoopingSelectorItemAutomationPeer> Row;
                Status = Selector->GetContainerAutomationPeerForItem(m_Item.Get(), Row);
                if (SUCCEEDED(Status) && !Row)
                {
                    Status = Realize();
                    if (SUCCEEDED(Status))
                        Status = Selector->GetContainerAutomationPeerForItem(m_Item.Get(), Row);
                }
                if (FAILED(Status) || !Row)
                    return Status;
                return Row.As(Container);
            }

            /* Asks the row peer; with no row the answer is Fallback */
            template <class Value>
            HRESULT
            Ask(
                _In_ HRESULT (STDMETHODCALLTYPE wuxap::IAutomationPeer::*Call)(Value *),
                _Out_ Value *Result,
                _In_ Value Fallback)
            {
                rt::ComPtr<wuxap::IAutomationPeer> Container;
                const HRESULT Status = GetContainerAutomationPeer(Container);
                if (FAILED(Status))
                    return Status;
                if (!Container)
                {
                    *Result = Fallback;
                    return S_OK;
                }
                return (Container.Get()->*Call)(Result);
            }

            /* Asks the row peer; with no row there is no answer */
            template <class Value>
            HRESULT
            Ask(
                _In_ HRESULT (STDMETHODCALLTYPE wuxap::IAutomationPeer::*Call)(Value *),
                _Out_ Value *Result)
            {
                rt::ComPtr<wuxap::IAutomationPeer> Container;
                const HRESULT Status = GetContainerAutomationPeer(Container);
                if (FAILED(Status))
                    return Status;
                return Container ? (Container.Get()->*Call)(Result) : UiaInvalidOperation;
            }

            /* Same for the methods of the later peer interfaces */
            template <class Interface, class Value>
            HRESULT
            AskLater(
                _In_ HRESULT (STDMETHODCALLTYPE Interface::*Call)(Value *),
                _Out_ Value *Result)
            {
                rt::ComPtr<wuxap::IAutomationPeer> Container;
                HRESULT Status = GetContainerAutomationPeer(Container);
                if (FAILED(Status))
                    return Status;
                if (!Container)
                    return UiaInvalidOperation;

                rt::ComPtr<Interface> Later;
                Status = Container.As(Later);
                return FAILED(Status) ? Status : (Later.Get()->*Call)(Result);
            }

            rt::ComPtr<IInspectable> m_Item;
            wuxap::ILoopingSelectorAutomationPeer *m_PendingParent;
            rt::ComPtr<IWeakReference> m_Parent;
            INT32 m_Index = 0;
        };

        HRESULT
        LoopingSelectorAutomationPeer::GetDataAutomationPeerForItem(
            _In_ IInspectable *Item,
            _Out_ rt::ComPtr<LoopingSelectorItemDataAutomationPeer> &Peer)
        {
            Peer.Reset();

            const auto Known = m_DataPeers.find(Item);
            if (Known != m_DataPeers.end())
            {
                Peer = Known->second;
                return S_OK;
            }

            rt::ComPtr<wuxap::ILoopingSelectorItemDataAutomationPeer> Created;
            HRESULT Status = LoopingSelectorItemDataAutomationPeer::Create(nullptr,
                                                                            nullptr,
                                                                            Created.Put(),
                                                                            Item,
                                                                            static_cast<wuxap::ILoopingSelectorAutomationPeer *>(this));
            if (FAILED(Status))
                return Status;

            Peer = static_cast<LoopingSelectorItemDataAutomationPeer *>(Created.Get());
            try
            {
                m_DataPeers.emplace(Item, Peer);
            }
            catch (...)
            {
                Peer.Reset();
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        /* Every item of the column, each pointed at by the row showing it, if any */
        STDMETHODIMP
        LoopingSelectorAutomationPeer::GetChildrenCore(
            _COM_Outptr_result_maybenull_ wuxap::PeerList **Result)
        {
            *Result = nullptr;

            rt::ComPtr<wuxcp::ILoopingSelector> Owner;
            HRESULT Status = GetOwner(Owner);
            if (FAILED(Status))
                return Status;

            auto Children = rt::Make<PeerVector>();
            if (!Children)
                return E_OUTOFMEMORY;

            if (Owner)
            {
                rt::ComPtr<wfc::IVector<IInspectable *>> Items;
                UINT32 Count = 0;
                Status = Owner->get_Items(Items.Put());
                if (SUCCEEDED(Status) && Items)
                    Status = Items->get_Size(&Count);
                if (FAILED(Status))
                    return Status;

                for (UINT32 Index = 0; Index < Count; Index++)
                {
                    rt::ComPtr<IInspectable> Item;
                    rt::ComPtr<LoopingSelectorItemDataAutomationPeer> Data;
                    Status = Items->GetAt(Index, Item.Put());
                    if (SUCCEEDED(Status))
                        Status = GetDataAutomationPeerForItem(Item.Get(), Data);
                    if (FAILED(Status))
                        return Status;

                    if (Data)
                    {
                        Data->SetIndex(static_cast<INT32>(Index));

                        rt::ComPtr<wuxap::ILoopingSelectorItemAutomationPeer> Row;
                        Status = GetContainerAutomationPeerForItem(Item.Get(), Row);
                        if (SUCCEEDED(Status) && Row)
                        {
                            rt::ComPtr<wuxap::IAutomationPeer> RowPeer;
                            rt::ComPtr<wuxap::IAutomationPeer> DataPeer;
                            Status = Row.As(RowPeer);
                            if (SUCCEEDED(Status))
                                Status = Data.As(DataPeer);
                            if (SUCCEEDED(Status))
                                Status = RowPeer->put_EventsSource(DataPeer.Get());
                        }
                        if (FAILED(Status))
                            return Status;
                    }

                    rt::ComPtr<wuxap::IAutomationPeer> Child;
                    Status = Data.As(Child);
                    if (SUCCEEDED(Status))
                        Status = Children->Append(Child.Get());
                    if (FAILED(Status))
                        return Status;
                }
            }

            *Result = static_cast<wuxap::PeerList *>(Children.Detach());
            return S_OK;
        }

        HRESULT
        LoopingSelectorAutomationPeer::FindStartIndex(
            _In_opt_ wuxap::RawProvider *StartAfter,
            _In_ wfc::IVector<IInspectable *> *Items,
            _Out_ INT32 *Start)
        {
            *Start = -1;
            if (!StartAfter)
                return S_OK;

            rt::ComPtr<wuxap::IAutomationPeerProtected> Protected;
            rt::ComPtr<wuxap::IAutomationPeer> Peer;
            rt::ComPtr<wuxap::ILoopingSelectorItemDataAutomationPeer> Data;
            HRESULT Status = Outer()->QueryInterface(__uuidof(wuxap::IAutomationPeerProtected), Protected.PutVoid());
            if (SUCCEEDED(Status))
                Status = Protected->PeerFromProvider(StartAfter, Peer.Put());
            if (SUCCEEDED(Status))
                Status = Peer.As(Data);
            if (FAILED(Status) || !Data)
                return Status;

            UINT32 Index = 0;
            boolean Found = FALSE;
            Status = Items->IndexOf(static_cast<LoopingSelectorItemDataAutomationPeer *>(Data.Get())->Item(), &Index, &Found);
            if (SUCCEEDED(Status) && Found)
                *Start = static_cast<INT32>(Index);
            return Status;
        }

        STDMETHODIMP
        LoopingSelectorAutomationPeer::FindItemByProperty(
            _In_opt_ wuxap::RawProvider *StartAfter,
            _In_opt_ wuxa::IAutomationProperty *Property,
            _In_opt_ IInspectable *Value,
            _COM_Outptr_result_maybenull_ wuxap::RawProvider **Result)
        {
            *Result = nullptr;

            rt::ComPtr<wuxcp::ILoopingSelector> Owner;
            rt::ComPtr<wfc::IVector<IInspectable *>> Items;
            HRESULT Status = GetOwner(Owner);
            if (SUCCEEDED(Status) && Owner)
                Status = Owner->get_Items(Items.Put());
            if (FAILED(Status) || !Items)
                return Status;

            UINT32 Count = 0;
            INT32 Start = -1;
            SearchProperty Kind = SearchProperty::Any;
            Status = Items->get_Size(&Count);
            if (SUCCEEDED(Status))
                Status = FindStartIndex(StartAfter, Items.Get(), &Start);
            if (SUCCEEDED(Status))
                Status = ClassifySearchProperty(Property, &Kind);
            if (FAILED(Status))
                return Status;

            rt::String WantedName;
            boolean WantSelected = FALSE;
            rt::ComPtr<IInspectable> SelectedItem;
            if (Kind == SearchProperty::Name && Value)
            {
                Status = UnboxString(Value, WantedName.Put());
            }
            else if (Kind == SearchProperty::IsSelected && Value)
            {
                rt::ComPtr<wf::IReference<bool>> Wanted;
                Status = Value->QueryInterface(__uuidof(wf::IReference<bool>), Wanted.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Wanted->get_Value(&WantSelected);
                if (SUCCEEDED(Status))
                    Status = Owner->get_SelectedItem(SelectedItem.Put());
            }
            if (FAILED(Status))
                return Status;

            for (INT32 Index = Start + 1; Index < static_cast<INT32>(Count); Index++)
            {
                rt::ComPtr<IInspectable> Item;
                rt::ComPtr<LoopingSelectorItemDataAutomationPeer> Data;
                Status = Items->GetAt(static_cast<UINT32>(Index), Item.Put());
                if (SUCCEEDED(Status))
                    Status = GetDataAutomationPeerForItem(Item.Get(), Data);
                if (FAILED(Status))
                    return Status;

                bool Match = false;
                if (Kind == SearchProperty::Any)
                {
                    Match = true;
                }
                else if (Kind == SearchProperty::Name)
                {
                    rt::ComPtr<wuxap::IAutomationPeer> Peer;
                    rt::String Name;
                    Status = Data.As(Peer);
                    if (SUCCEEDED(Status))
                        Status = Peer->GetName(Name.Put());
                    if (FAILED(Status))
                        return Status;

                    INT32 Order = 0;
                    WindowsCompareStringOrdinal(Name.Get(), WantedName.Get(), &Order);
                    Match = Order == 0;
                }
                else if (Kind == SearchProperty::IsSelected)
                {
                    const bool IsSelected = Data->Item() == SelectedItem.Get();
                    Match = IsSelected == (WantSelected != FALSE);
                }
                if (!Match)
                    continue;

                rt::ComPtr<wuxap::IAutomationPeer> Found;
                Status = Data.As(Found);
                return FAILED(Status) ? Status : ProviderFromPeer(Outer(), Found.Get(), Result);
            }
            return S_OK;
        }

        /* Peer of one row; it stands for the data peer of the item the row shows */
        class LoopingSelectorItemAutomationPeer final
            : public OwnedPeer<LoopingSelectorItemAutomationPeer,
                               wuxap::ILoopingSelectorItemAutomationPeer,
                               wuxapr::IScrollItemProvider,
                               wuxapr::ISelectionItemProvider,
                               AutomationPeerOverrides<LoopingSelectorItemAutomationPeer>>
        {
        public:
            explicit LoopingSelectorItemAutomationPeer(
                _In_ wuxcp::ILoopingSelectorItem *Owner) noexcept : m_PendingOwner(Owner)
            {
            }

            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Automation.Peers.LoopingSelectorItemAutomationPeer"; }

            HRESULT
            Initialize()
            {
                HRESULT Status = ComposeForOwner(m_PendingOwner);
                m_PendingOwner = nullptr;
                return FAILED(Status) ? Status : UpdateEventSource();
            }

            HRESULT
            GetDataAutomationPeer(
                _Out_ rt::ComPtr<LoopingSelectorItemDataAutomationPeer> &Data)
            {
                Data.Reset();

                rt::ComPtr<wuxcp::ILoopingSelectorItem> Owner;
                rt::ComPtr<wuxc::IContentControl> Content;
                rt::ComPtr<IInspectable> Item;
                HRESULT Status = GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;
                Status = Owner.As(Content);
                if (SUCCEEDED(Status))
                    Status = Content->get_Content(Item.Put());
                if (FAILED(Status) || !Item)
                    return Status;

                wuxcp::ILoopingSelector *Parent = ItemAutomationFrom(Owner.Get())->AutomationParent();
                if (!Parent)
                    return S_OK;

                rt::ComPtr<wux::IUIElement> ParentElement;
                rt::ComPtr<wuxap::IAutomationPeer> ParentPeer;
                rt::ComPtr<wuxap::ILoopingSelectorAutomationPeer> Selector;
                Status = Parent->QueryInterface(__uuidof(wux::IUIElement), ParentElement.PutVoid());
                if (SUCCEEDED(Status))
                    Status = CreatePeerForElement(ParentElement.Get(), ParentPeer.Put());
                if (SUCCEEDED(Status))
                    Status = ParentPeer.As(Selector);
                if (FAILED(Status))
                    return Status;
                return static_cast<LoopingSelectorAutomationPeer *>(Selector.Get())->GetDataAutomationPeerForItem(Item.Get(), Data);
            }

            /* Events of the row are raised as events of the item's data peer */
            HRESULT
            UpdateEventSource()
            {
                rt::ComPtr<LoopingSelectorItemDataAutomationPeer> Data;
                HRESULT Status = GetDataAutomationPeer(Data);
                if (FAILED(Status) || !Data)
                    return Status;

                auto Peer = Self<wuxap::IAutomationPeer>();
                rt::ComPtr<wuxap::IAutomationPeer> Source;
                Status = Data.As(Source);
                if (FAILED(Status))
                    return Status;
                return Peer ? Peer->put_EventsSource(Source.Get()) : E_NOINTERFACE;
            }

            /* IAutomationPeerOverrides */

            STDMETHODIMP
            GetPatternCore(
                _In_ wuxap::PatternInterface Pattern,
                _COM_Outptr_result_maybenull_ IInspectable **Result) override
            {
                if (Pattern == wuxap::PatternInterface_ScrollItem || Pattern == wuxap::PatternInterface_SelectionItem)
                    return SelfAsInspectable(Outer(), Result);
                return AutomationPeerOverrides::GetPatternCore(Pattern, Result);
            }

            STDMETHODIMP
            GetAutomationControlTypeCore(
                _Out_ wuxap::AutomationControlType *Result) override
            {
                *Result = wuxap::AutomationControlType_ListItem;
                return S_OK;
            }

            STDMETHODIMP
            GetClassNameCore(
                _Out_ HSTRING *Result) override
            {
                return rt::MakeString(L"LoopingSelectorItem", Result);
            }

            /* A row has focus when its column does and it is the selected row */
            STDMETHODIMP
            HasKeyboardFocusCore(
                _Out_ boolean *Result) override
            {
                *Result = FALSE;

                rt::ComPtr<wuxap::IAutomationPeer> Parent;
                HRESULT Status = GetParentAutomationPeer(Parent);
                if (FAILED(Status) || !Parent)
                    return Status;

                boolean ColumnFocused = FALSE;
                Status = Parent->HasKeyboardFocus(&ColumnFocused);
                if (FAILED(Status) || !ColumnFocused)
                    return Status;
                return get_IsSelected(Result);
            }

            STDMETHODIMP
            IsKeyboardFocusableCore(
                _Out_ boolean *Result) override
            {
                *Result = FALSE;

                rt::ComPtr<wuxap::IAutomationPeer> Parent;
                const HRESULT Status = GetParentAutomationPeer(Parent);
                if (FAILED(Status) || !Parent)
                    return Status;
                return Parent->IsKeyboardFocusable(Result);
            }

            /* IScrollItemProvider */

            STDMETHODIMP
            ScrollIntoView() override
            {
                rt::ComPtr<wuxcp::ILoopingSelectorItem> Owner;
                HRESULT Status = GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;

                wuxcp::ILoopingSelector *Parent = ItemAutomationFrom(Owner.Get())->AutomationParent();
                if (!Parent)
                    return S_OK;

                rt::ComPtr<wuxc::IContentControl> Content;
                rt::ComPtr<IInspectable> Item;
                Status = Owner.As(Content);
                if (SUCCEEDED(Status))
                    Status = Content->get_Content(Item.Put());
                return FAILED(Status) ? Status : SelectorAutomationFrom(Parent)->AutomationTryScrollItemIntoView(Item.Get());
            }

            /* ISelectionItemProvider */

            STDMETHODIMP
            get_IsSelected(
                _Out_ boolean *Value) override
            {
                *Value = FALSE;

                rt::ComPtr<wuxcp::ILoopingSelectorItem> Owner;
                const HRESULT Status = GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;
                return ItemAutomationFrom(Owner.Get())->AutomationGetIsSelected(Value);
            }

            STDMETHODIMP
            get_SelectionContainer(
                _COM_Outptr_result_maybenull_ wuxap::RawProvider **Value) override
            {
                *Value = nullptr;

                rt::ComPtr<wuxap::IAutomationPeer> Container;
                const HRESULT Status = GetParentAutomationPeer(Container);
                if (FAILED(Status) || !Container)
                    return Status;
                return ProviderFromPeer(Outer(), Container.Get(), Value);
            }

            STDMETHODIMP
            AddToSelection() override
            {
                return UiaInvalidOperation;
            }

            STDMETHODIMP
            RemoveFromSelection() override
            {
                return UiaInvalidOperation;
            }

            STDMETHODIMP
            Select() override
            {
                rt::ComPtr<wuxcp::ILoopingSelectorItem> Owner;
                const HRESULT Status = GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;

                LoopingSelectorItemAutomation *Row = ItemAutomationFrom(Owner.Get());
                wuxcp::ILoopingSelector *Parent = Row->AutomationParent();
                if (!Parent)
                    return S_OK;
                return SelectorAutomationFrom(Parent)->AutomationScrollToVisualIndex(Row->AutomationVisualIndex(), true);
            }

        private:
            HRESULT
            GetParentAutomationPeer(
                _Out_ rt::ComPtr<wuxap::IAutomationPeer> &Parent)
            {
                Parent.Reset();

                rt::ComPtr<wuxcp::ILoopingSelectorItem> Owner;
                HRESULT Status = GetOwner(Owner);
                if (FAILED(Status) || !Owner)
                    return Status;

                wuxcp::ILoopingSelector *Selector = ItemAutomationFrom(Owner.Get())->AutomationParent();
                if (!Selector)
                    return S_OK;

                rt::ComPtr<wux::IUIElement> Element;
                Status = Selector->QueryInterface(__uuidof(wux::IUIElement), Element.PutVoid());
                return FAILED(Status) ? Status : CreatePeerForElement(Element.Get(), Parent.Put());
            }

            wuxcp::ILoopingSelectorItem *m_PendingOwner;
        };

        /* Peers of the picker flyout presenters differ only in class, name and control type */
        template <class Marker>
        struct PresenterPeerInfo;

        template <>
        struct PresenterPeerInfo<wuxap::IDatePickerFlyoutPresenterAutomationPeer>
        {
            static constexpr PCWSTR RuntimeClass = L"Windows.UI.Xaml.Automation.Peers.DatePickerFlyoutPresenterAutomationPeer";
            static constexpr PCWSTR ControlClass = L"DatePickerFlyoutPresenter";
            static constexpr UINT NameId = IDS_PHONE_DATE_PICKER;
            static constexpr bool Pane = true;
        };

        template <>
        struct PresenterPeerInfo<wuxap::ITimePickerFlyoutPresenterAutomationPeer>
        {
            static constexpr PCWSTR RuntimeClass = L"Windows.UI.Xaml.Automation.Peers.TimePickerFlyoutPresenterAutomationPeer";
            static constexpr PCWSTR ControlClass = L"TimePickerFlyoutPresenter";
            static constexpr UINT NameId = IDS_PHONE_TIME_PICKER;
            static constexpr bool Pane = false;
        };

        template <>
        struct PresenterPeerInfo<wuxap::IListPickerFlyoutPresenterAutomationPeer>
        {
            static constexpr PCWSTR RuntimeClass = L"Windows.UI.Xaml.Automation.Peers.ListPickerFlyoutPresenterAutomationPeer";
            static constexpr PCWSTR ControlClass = L"ListPickerFlyoutPresenter";
            static constexpr UINT NameId = IDS_PHONE_LIST_PICKER;
            static constexpr bool Pane = false;
        };

        template <>
        struct PresenterPeerInfo<wuxap::IPickerFlyoutPresenterAutomationPeer>
        {
            static constexpr PCWSTR RuntimeClass = L"Windows.UI.Xaml.Automation.Peers.PickerFlyoutPresenterAutomationPeer";
            static constexpr PCWSTR ControlClass = L"PickerFlyoutPresenter";
            static constexpr UINT NameId = IDS_PHONE_PICKER;
            static constexpr bool Pane = false;
        };

        template <class Marker>
        class PresenterAutomationPeer final
            : public OwnedPeer<PresenterAutomationPeer<Marker>, Marker, AutomationPeerOverrides<PresenterAutomationPeer<Marker>>>
        {
            using Info = PresenterPeerInfo<Marker>;

        public:
            explicit PresenterAutomationPeer(
                _In_ IInspectable *Owner) noexcept : m_PendingOwner(Owner)
            {
            }

            static const wchar_t *ClassName() { return Info::RuntimeClass; }

            HRESULT
            Initialize()
            {
                const HRESULT Status = this->ComposeForOwner(m_PendingOwner);
                m_PendingOwner = nullptr;
                return Status;
            }

            STDMETHODIMP
            GetClassNameCore(
                _Out_ HSTRING *Result) override
            {
                return rt::MakeString(Info::ControlClass, Result);
            }

            STDMETHODIMP
            GetNameCore(
                _Out_ HSTRING *Result) override
            {
                return LoadPhoneString(Info::NameId, Result);
            }

            STDMETHODIMP
            GetAutomationControlTypeCore(
                _Out_ wuxap::AutomationControlType *Result) override
            {
                if constexpr (Info::Pane)
                {
                    *Result = wuxap::AutomationControlType_Pane;
                    return S_OK;
                }
                else
                {
                    return AutomationPeerOverrides<PresenterAutomationPeer<Marker>>::GetAutomationControlTypeCore(Result);
                }
            }

        private:
            IInspectable *m_PendingOwner;
        };

        template <class Marker>
        HRESULT
        MakePresenterPeer(
            _In_ IInspectable *Owner,
            _COM_Outptr_ wuxap::IAutomationPeer **Peer)
        {
            rt::ComPtr<Marker> Created;
            const HRESULT Status = PresenterAutomationPeer<Marker>::Create(nullptr, nullptr, Created.Put(), Owner);
            if (FAILED(Status))
                return Status;
            return Created->QueryInterface(__uuidof(wuxap::IAutomationPeer), reinterpret_cast<void **>(Peer));
        }
    }

    HRESULT
    CreatePeerForElement(
        _In_ wux::IUIElement *Element,
        _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Peer)
    {
        *Peer = nullptr;
        rt::ComPtr<wuxap::IFrameworkElementAutomationPeerStatics> Statics;
        const HRESULT Status = GetStatics(FrameworkPeerClass, Statics);
        return FAILED(Status) ? Status : Statics->CreatePeerForElement(Element, Peer);
    }

    HRESULT
    RaiseAutomationEventIfListener(
        _In_ wux::IUIElement *Element,
        _In_ wuxap::AutomationEvents Event)
    {
        boolean Listening = FALSE;
        HRESULT Status = AutomationListenerExists(Event, &Listening);
        if (FAILED(Status) || !Listening)
            return Status;

        rt::ComPtr<wuxap::IAutomationPeer> Peer;
        Status = CreatePeerForElement(Element, Peer.Put());
        if (FAILED(Status) || !Peer)
            return Status;
        return Peer->RaiseAutomationEvent(Event);
    }

    HRESULT
    RaiseAutomationPropertyChanged(
        _In_ wux::IUIElement *Element,
        _In_ wuxa::IAutomationProperty *Property,
        _In_opt_ IInspectable *OldValue,
        _In_opt_ IInspectable *NewValue,
        _In_ bool OnlyWithListener)
    {
        HRESULT Status = S_OK;
        if (OnlyWithListener)
        {
            boolean Listening = FALSE;
            Status = AutomationListenerExists(wuxap::AutomationEvents_PropertyChanged, &Listening);
            if (FAILED(Status) || !Listening)
                return Status;
        }

        rt::ComPtr<wuxap::IAutomationPeer> Peer;
        Status = CreatePeerForElement(Element, Peer.Put());
        if (FAILED(Status) || !Peer)
            return Status;
        return Peer->RaisePropertyChangedEvent(Property, OldValue, NewValue);
    }

    /* A framework without the private focus call has nothing to move */
    HRESULT
    SetAutomationFocusIfListener(
        _In_ wux::IUIElement *Element)
    {
        boolean Listening = FALSE;
        HRESULT Status = AutomationListenerExists(wuxap::AutomationEvents_AutomationFocusChanged, &Listening);
        if (FAILED(Status) || !Listening)
            return Status;

        rt::ComPtr<wuxap::IAutomationPeer> Peer;
        Status = CreatePeerForElement(Element, Peer.Put());
        if (FAILED(Status) || !Peer)
            return Status;

        auto Focus = Peer.TryAs<wuxap::IAutomationPeerPrivate>();
        return Focus ? Focus->SetAutomationFocus() : S_OK;
    }

    /* What a narrator reads for an item: its own text, then a boxed value, then its custom text */
    HRESULT
    GetAutomationPlainText(
        _In_ IInspectable *Item,
        _Outptr_result_maybenull_ HSTRING *Text)
    {
        *Text = nullptr;
        if (!Item)
            return WindowsCreateString(L"", 0, Text);

        rt::ComPtr<IInspectable> Object(Item);
        HRESULT Status = S_OK;
        if (auto Stringable = Object.TryAs<wf::IStringable>())
        {
            Status = Stringable->ToString(Text);
            if (FAILED(Status) || *Text)
                return Status;
        }

        if (auto Boxed = Object.TryAs<wf::IPropertyValue>())
        {
            wf::PropertyType Type = wf::PropertyType_Empty;
            Status = Boxed->get_Type(&Type);
            if (FAILED(Status))
                return Status;

            const bool Scalar = (Type >= wf::PropertyType_UInt8 && Type <= wf::PropertyType_String) || Type == wf::PropertyType_Guid;
            if (Scalar)
            {
                Status = FormatBoxedValue(Boxed.Get(), Type, Text);
                if (FAILED(Status) || *Text)
                    return Status;
            }
        }

        if (auto Custom = Object.TryAs<wuxd::ICustomPropertyProvider>())
        {
            Status = Custom->GetStringRepresentation(Text);
            if (FAILED(Status) || *Text)
                return Status;
        }
        return WindowsCreateString(L"", 0, Text);
    }

    /* A container takes on the automation properties its item sets, leaving its own defaults otherwise */
    HRESULT
    CopyAutomationProperties(
        _In_ wux::IDependencyObject *Source,
        _In_ wux::IDependencyObject *Target)
    {
        using Statics = wuxa::IAutomationPropertiesStatics;
        rt::ComPtr<Statics> Properties;
        HRESULT Status = GetStatics(PropertiesClass, Properties);
        if (FAILED(Status))
            return Status;

        struct TextProperty
        {
            HRESULT (STDMETHODCALLTYPE Statics::*Get)(wux::IDependencyObject *, HSTRING *);
            HRESULT (STDMETHODCALLTYPE Statics::*Set)(wux::IDependencyObject *, HSTRING);
        };

        const auto CopyText = [&](const TextProperty &Property) -> HRESULT {
            rt::String Value;
            const HRESULT Result = (Properties.Get()->*Property.Get)(Source, Value.Put());
            if (FAILED(Result) || !Value.Get())
                return Result;
            return (Properties.Get()->*Property.Set)(Target, Value.Get());
        };

        static constexpr TextProperty Leading[] = {
            { &Statics::GetAcceleratorKey, &Statics::SetAcceleratorKey },
            { &Statics::GetAccessKey, &Statics::SetAccessKey },
            { &Statics::GetAutomationId, &Statics::SetAutomationId },
            { &Statics::GetHelpText, &Statics::SetHelpText },
        };
        for (const auto &Property : Leading)
        {
            Status = CopyText(Property);
            if (FAILED(Status))
                return Status;
        }

        boolean Required = FALSE;
        Status = Properties->GetIsRequiredForForm(Source, &Required);
        if (SUCCEEDED(Status) && Required)
            Status = Properties->SetIsRequiredForForm(Target, Required);
        if (FAILED(Status))
            return Status;

        static constexpr TextProperty Trailing[] = {
            { &Statics::GetItemStatus, &Statics::SetItemStatus },
            { &Statics::GetItemType, &Statics::SetItemType },
            { &Statics::GetName, &Statics::SetName },
        };
        for (const auto &Property : Trailing)
        {
            Status = CopyText(Property);
            if (FAILED(Status))
                return Status;
        }

        rt::ComPtr<wux::IUIElement> Label;
        Status = Properties->GetLabeledBy(Source, Label.Put());
        if (SUCCEEDED(Status) && Label)
            Status = Properties->SetLabeledBy(Target, Label.Get());
        if (FAILED(Status))
            return Status;

        wuxap::AutomationLiveSetting Live = static_cast<wuxap::AutomationLiveSetting>(0);
        Status = Properties->GetLiveSetting(Source, &Live);
        if (SUCCEEDED(Status) && Live != static_cast<wuxap::AutomationLiveSetting>(0))
            Status = Properties->SetLiveSetting(Target, Live);
        if (FAILED(Status))
            return Status;

        /* Content is the default view, so only a raw or control view is carried over */
        rt::ComPtr<wuxa::IAutomationPropertiesStatics2> Views;
        wuxap::AccessibilityView View = wuxap::AccessibilityView_Content;
        Status = GetStatics(PropertiesClass, Views);
        if (SUCCEEDED(Status))
            Status = Views->GetAccessibilityView(Source, &View);
        if (SUCCEEDED(Status) && View != wuxap::AccessibilityView_Content)
            Status = Views->SetAccessibilityView(Target, View);
        return Status;
    }

    HRESULT
    CreateLoopingSelectorAutomationPeer(
        _In_ wuxcp::ILoopingSelector *Owner,
        _COM_Outptr_ wuxap::IAutomationPeer **Peer)
    {
        *Peer = nullptr;
        rt::ComPtr<wuxap::ILoopingSelectorAutomationPeer> Created;
        const HRESULT Status = LoopingSelectorAutomationPeer::Create(nullptr, nullptr, Created.Put(), Owner);
        if (FAILED(Status))
            return Status;
        return Created->QueryInterface(__uuidof(wuxap::IAutomationPeer), reinterpret_cast<void **>(Peer));
    }

    HRESULT
    ClearLoopingSelectorPeerMap(
        _In_ wuxap::ILoopingSelectorAutomationPeer *Peer)
    {
        static_cast<LoopingSelectorAutomationPeer *>(Peer)->ClearPeerMap();
        return S_OK;
    }

    HRESULT
    CreateLoopingSelectorItemAutomationPeer(
        _In_ wuxcp::ILoopingSelectorItem *Owner,
        _COM_Outptr_ wuxap::IAutomationPeer **Peer)
    {
        *Peer = nullptr;
        rt::ComPtr<wuxap::ILoopingSelectorItemAutomationPeer> Created;
        const HRESULT Status = LoopingSelectorItemAutomationPeer::Create(nullptr, nullptr, Created.Put(), Owner);
        if (FAILED(Status))
            return Status;
        return Created->QueryInterface(__uuidof(wuxap::IAutomationPeer), reinterpret_cast<void **>(Peer));
    }

    /* A recycled row shows another item now: point its events and index at that item */
    HRESULT
    RefreshLoopingSelectorItemPeer(
        _In_ wuxap::ILoopingSelectorItemAutomationPeer *Peer,
        _In_ INT32 Index)
    {
        auto *Row = static_cast<LoopingSelectorItemAutomationPeer *>(Peer);
        HRESULT Status = Row->UpdateEventSource();
        if (FAILED(Status))
            return Status;

        rt::ComPtr<LoopingSelectorItemDataAutomationPeer> Data;
        Status = Row->GetDataAutomationPeer(Data);
        if (SUCCEEDED(Status) && Data)
            Data->SetIndex(Index);
        return Status;
    }

    HRESULT
    CreatePresenterAutomationPeer(
        _In_ PresenterPeerKind Kind,
        _In_ IInspectable *Owner,
        _COM_Outptr_ wuxap::IAutomationPeer **Peer)
    {
        *Peer = nullptr;
        switch (Kind)
        {
            case PresenterPeerKind::DatePicker:
                return MakePresenterPeer<wuxap::IDatePickerFlyoutPresenterAutomationPeer>(Owner, Peer);
            case PresenterPeerKind::TimePicker:
                return MakePresenterPeer<wuxap::ITimePickerFlyoutPresenterAutomationPeer>(Owner, Peer);
            case PresenterPeerKind::ListPicker:
                return MakePresenterPeer<wuxap::IListPickerFlyoutPresenterAutomationPeer>(Owner, Peer);
            case PresenterPeerKind::Picker:
                return MakePresenterPeer<wuxap::IPickerFlyoutPresenterAutomationPeer>(Owner, Peer);
        }
        return E_INVALIDARG;
    }
}
