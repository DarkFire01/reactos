/*
 * PROJECT:     ReactOS Xml Dom Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Node lists, named node maps, their iterator and the DOM implementation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "xmldom.hpp"


namespace
{
    /*
     * What a list or map shows. Live kinds are gathered again whenever the tree changed since the
     * last look; a snapshot keeps the nodes a query found, holding each of them.
     */
    class XmlItems
    {
    public:
        XmlItems() = default;
        XmlItems(const XmlItems &) = delete;
        XmlItems &operator=(const XmlItems &) = delete;

        ~XmlItems()
        {
            if (!m_Tree)
                return;
            XLock Lock(m_Tree->Lock);
            if (m_Root)
                XNodeUnpin(m_Root);
            for (XNode *Item : m_Pinned)
                XNodeUnpin(Item);
        }

        void
        Live(
            _In_ XNode *Root,
            _In_ int Kind,
            _In_ std::wstring_view Name)
        {
            m_Name = Name;
            m_Tree = Root->Tree->shared_from_this();
            m_Root = Root;
            m_Kind = Kind;
            XNodePin(Root);
        }

        void
        Fixed(
            _In_ XTree *Tree,
            _In_ const std::vector<XNode *> &Items)
        {
            m_Tree = Tree->shared_from_this();
            m_Items = Items;
            m_Pinned.reserve(Items.size());
            for (XNode *Item : Items)
            {
                XNodePin(Item);
                m_Pinned.push_back(Item);
            }
            m_Fixed = true;
        }

        XTree *Tree() const { return m_Tree.get(); }
        XNode *Root() const { return m_Root; }
        int Kind() const { return m_Kind; }

        /* Locks the tree for the holder's scope; a list with no tree is always empty and needs none */
        class Guard
        {
        public:
            explicit Guard(
                _In_ XTree *Tree) : m_Locked(Tree)
            {
                if (m_Locked)
                    m_Locked->Lock.lock();
            }

            Guard(const Guard &) = delete;
            Guard &operator=(const Guard &) = delete;

            ~Guard()
            {
                if (m_Locked)
                    m_Locked->Lock.unlock();
            }

        private:
            XTree *m_Locked;
        };

        XTree *Locked() const { return m_Tree.get(); }

        ULONG Version() const { return m_Tree ? m_Tree->Version : 0; }

        /* Current items; the caller holds the lock */
        const std::vector<XNode *> &
        Items()
        {
            if (m_Fixed || !m_Tree || (m_Valid && m_Seen == m_Tree->Version))
                return m_Items;

            m_Items.clear();
            m_Valid = false;
            Gather();
            m_Seen = m_Tree->Version;
            m_Valid = true;
            return m_Items;
        }

    private:
        void
        Gather()
        {
            switch (m_Kind)
            {
            case static_cast<int>(XListKind::Children):
                for (XNode *Child = m_Root->FirstChild; Child; Child = Child->Next)
                    m_Items.push_back(Child);
                break;
            case static_cast<int>(XListKind::Elements):
            {
                std::vector<XNode *> Pending;

                for (XNode *Child = m_Root->LastChild; Child; Child = Child->Prev)
                    Pending.push_back(Child);
                while (!Pending.empty())
                {
                    XNode *Node = Pending.back();
                    Pending.pop_back();

                    if (Node->Type != wdxd::NodeType_ElementNode)
                        continue;
                    if (m_Name == L"*" || Node->Name == m_Name)
                        m_Items.push_back(Node);
                    for (XNode *Child = Node->LastChild; Child; Child = Child->Prev)
                        Pending.push_back(Child);
                }
                break;
            }
            case MapAttributes:
            case MapEntities:
                m_Items = m_Root->Attributes;
                break;
            case MapNotations:
                m_Items = m_Root->Notations;
                break;
            default:
                break;
            }
        }

    public:
        static constexpr int MapAttributes = 0x100 | static_cast<int>(XMapKind::Attributes);
        static constexpr int MapEntities = 0x100 | static_cast<int>(XMapKind::Entities);
        static constexpr int MapNotations = 0x100 | static_cast<int>(XMapKind::Notations);

    private:
        XTreeRef m_Tree;
        XNode *m_Root = nullptr;
        int m_Kind = static_cast<int>(XListKind::Snapshot);
        std::wstring m_Name;
        std::vector<XNode *> m_Items;
        std::vector<XNode *> m_Pinned;
        ULONG m_Seen = 0;
        bool m_Valid = false;
        bool m_Fixed = false;
    };

    /* Walks the items of a list or map, failing once the tree changes under it */
    class XmlNodeWalker final : public rt::Object<XmlNodeWalker, XmlNodeIterator>
    {
    public:
        static const wchar_t *ClassName() { return rt::InterfaceName<XmlNodeIterator>::Value; }

        XmlNodeWalker(
            _In_ IUnknown *Owner,
            _In_ XmlItems *Items) : m_Owner(Owner), m_Items(Items)
        {
            XmlItems::Guard Lock(m_Items->Locked());

            m_Version = m_Items->Version();
        }

        STDMETHODIMP
        get_Current(
            wdxd::IXmlNode **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;

            XmlItems::Guard Lock(m_Items->Locked());
            if (m_Items->Version() != m_Version)
                return E_CHANGED_STATE;

            const std::vector<XNode *> &Items = m_Items->Items();
            if (m_Index >= Items.size())
                return E_BOUNDS;
            return XmlWrapAs(Items[m_Index], Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;

            XmlItems::Guard Lock(m_Items->Locked());
            if (m_Items->Version() != m_Version)
                return E_CHANGED_STATE;
            *HasCurrent = m_Index < m_Items->Items().size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;

            XmlItems::Guard Lock(m_Items->Locked());
            if (m_Items->Version() != m_Version)
                return E_CHANGED_STATE;

            const size_t Size = m_Items->Items().size();
            if (m_Index < Size)
                m_Index++;
            *HasCurrent = m_Index < Size;
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            wdxd::IXmlNode **Items,
            UINT32 *Actual) override
        {
            UINT32 Copied = 0;
            HRESULT Status = S_OK;

            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;

            XmlItems::Guard Lock(m_Items->Locked());
            if (m_Items->Version() != m_Version)
                return E_CHANGED_STATE;

            const std::vector<XNode *> &List = m_Items->Items();
            while (Copied < Capacity && m_Index < List.size())
            {
                Status = XmlWrapAs(List[m_Index], &Items[Copied]);
                if (FAILED(Status))
                    break;
                Copied++;
                m_Index++;
            }
            if (FAILED(Status))
            {
                while (Copied)
                {
                    Copied--;
                    Items[Copied]->Release();
                    Items[Copied] = nullptr;
                }
                return Status;
            }
            *Actual = Copied;
            return S_OK;
        }

    private:
        rt::ComPtr<IUnknown> m_Owner;
        XmlItems *m_Items;
        ULONG m_Version = 0;
        size_t m_Index = 0;
    };

    /* The vector view and iterable halves both lists and maps share */
    template <class Derived, class Primary>
    class XmlCollection : public rt::Object<Derived, Primary, XmlNodeVectorView, XmlNodeIterable>
    {
    public:
        static constexpr bool WeakReferences = false;

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = { __uuidof(Primary), __uuidof(XmlNodeVectorView), __uuidof(XmlNodeIterable) };
            return List;
        }

        XmlItems &Content() { return m_Content; }

        STDMETHODIMP
        get_Length(
            UINT32 *Length) override
        {
            return get_Size(Length);
        }

        STDMETHODIMP
        Item(
            UINT32 Index,
            wdxd::IXmlNode **Node) override
        {
            if (!Node)
                return E_POINTER;
            *Node = nullptr;

            XmlItems::Guard Lock(m_Content.Locked());
            const std::vector<XNode *> &Items = m_Content.Items();
            if (Index >= Items.size())
                return S_OK;
            return XmlWrapAs(Items[Index], Node);
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            wdxd::IXmlNode **Node) override
        {
            if (!Node)
                return E_POINTER;
            *Node = nullptr;

            XmlItems::Guard Lock(m_Content.Locked());
            const std::vector<XNode *> &Items = m_Content.Items();
            if (Index >= Items.size())
                return E_BOUNDS;
            return XmlWrapAs(Items[Index], Node);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;

            XmlItems::Guard Lock(m_Content.Locked());
            *Size = static_cast<UINT32>(m_Content.Items().size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            wdxd::IXmlNode *Value,
            UINT32 *Index,
            boolean *Found) override
        {
            const XNode *Wanted = XmlSourceOf(Value);

            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            if (!Wanted)
                return S_OK;

            XmlItems::Guard Lock(m_Content.Locked());
            const std::vector<XNode *> &Items = m_Content.Items();
            for (size_t Position = 0; Position < Items.size(); Position++)
            {
                if (Items[Position] == Wanted)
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
            wdxd::IXmlNode **Items,
            UINT32 *Actual) override
        {
            UINT32 Copied = 0;
            HRESULT Status = S_OK;

            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;

            XmlItems::Guard Lock(m_Content.Locked());
            const std::vector<XNode *> &List = m_Content.Items();
            if (Start > List.size())
                return E_BOUNDS;
            while (Copied < Capacity && Start + Copied < List.size())
            {
                Status = XmlWrapAs(List[Start + Copied], &Items[Copied]);
                if (FAILED(Status))
                    break;
                Copied++;
            }
            if (FAILED(Status))
            {
                while (Copied)
                {
                    Copied--;
                    Items[Copied]->Release();
                    Items[Copied] = nullptr;
                }
                return Status;
            }
            *Actual = Copied;
            return S_OK;
        }

        STDMETHODIMP
        First(
            XmlNodeIterator **Iterator) override
        {
            return rt::MakeAs<XmlNodeIterator>(new (std::nothrow) XmlNodeWalker(this->Identity(), &m_Content), Iterator);
        }

    protected:
        XmlItems m_Content;
    };

    class XmlNodeList final : public XmlCollection<XmlNodeList, wdxd::IXmlNodeList>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Xml.Dom.XmlNodeList"; }
    };

    class XmlNamedNodeMap final : public XmlCollection<XmlNamedNodeMap, wdxd::IXmlNamedNodeMap>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Xml.Dom.XmlNamedNodeMap"; }

        STDMETHODIMP
        GetNamedItem(
            HSTRING Name,
            wdxd::IXmlNode **Node) override
        {
            if (!Node)
                return E_POINTER;
            *Node = nullptr;

            XmlItems::Guard Lock(m_Content.Locked());
            return XmlWrapAs(Find(rt::View(Name)), Node);
        }

        STDMETHODIMP
        SetNamedItem(
            wdxd::IXmlNode *Node,
            wdxd::IXmlNode **Previous) override
        {
            return Place(Node, false, Previous);
        }

        STDMETHODIMP
        RemoveNamedItem(
            HSTRING Name,
            wdxd::IXmlNode **Removed) override
        {
            XNode *Item;
            HRESULT Status;

            if (!Removed)
                return E_POINTER;
            *Removed = nullptr;

            XmlItems::Guard Lock(m_Content.Locked());
            Status = CheckRemove();
            if (FAILED(Status))
                return Status;
            Item = Find(rt::View(Name));
            if (!Item)
                return XmlNotFound;
            return Take(Item, Removed);
        }

        STDMETHODIMP
        GetNamedItemNS(
            IInspectable *NamespaceUri,
            HSTRING Name,
            wdxd::IXmlNode **Node) override
        {
            rt::String Uri;

            if (!NamespaceUri)
                return GetNamedItem(Name, Node);
            if (!Node)
                return E_POINTER;
            *Node = nullptr;
            if (FAILED(XmlUnboxString(NamespaceUri, Uri.Put())))
                return S_OK;

            XmlItems::Guard Lock(m_Content.Locked());
            return XmlWrapAs(FindNS(rt::View(Name), Uri.View()), Node);
        }

        STDMETHODIMP
        RemoveNamedItemNS(
            IInspectable *NamespaceUri,
            HSTRING Name,
            wdxd::IXmlNode **Removed) override
        {
            rt::String Uri;
            XNode *Item;
            HRESULT Status;

            if (!NamespaceUri)
                return RemoveNamedItem(Name, Removed);
            if (!Removed)
                return E_POINTER;
            *Removed = nullptr;
            Status = XmlUnboxString(NamespaceUri, Uri.Put());
            if (FAILED(Status))
                return Status;

            XmlItems::Guard Lock(m_Content.Locked());
            Status = CheckRemove();
            if (FAILED(Status))
                return Status;
            Item = FindNS(rt::View(Name), Uri.View());
            if (!Item)
                return XmlNotFound;
            return Take(Item, Removed);
        }

        STDMETHODIMP
        SetNamedItemNS(
            wdxd::IXmlNode *Node,
            wdxd::IXmlNode **Previous) override
        {
            return Place(Node, true, Previous);
        }

    private:
        /* Names that do not parse as qualified names match nothing */
        XNode *
        Find(
            _In_ std::wstring_view Name)
        {
            if (!XmlIsQName(Name))
                return nullptr;
            for (XNode *Item : m_Content.Items())
            {
                if (Item->Name == Name)
                    return Item;
            }
            return nullptr;
        }

        XNode *
        FindNS(
            _In_ std::wstring_view Local,
            _In_ std::wstring_view Uri)
        {
            if (Local.empty() || !XmlIsNcName(Local))
                return nullptr;
            for (XNode *Item : m_Content.Items())
            {
                if (Item->Uri == Uri && XNodeLocalName(Item) == Local)
                    return Item;
            }
            return nullptr;
        }

        HRESULT
        CheckRemove()
        {
            XNode *Owner = m_Content.Root();

            if (!Owner)
                return E_UNEXPECTED;
            if (XNodeIsReadOnly(Owner))
                return XmlNodeReadOnly;
            if (m_Content.Kind() != XmlItems::MapAttributes)
                return E_INVALIDARG;
            return S_OK;
        }

        HRESULT
        Take(
            _In_ XNode *Item,
            _Out_ wdxd::IXmlNode **Removed)
        {
            HRESULT Status = XmlWrapAs(Item, Removed);

            if (FAILED(Status))
                return Status;
            XNodeDetach(Item);
            return S_OK;
        }

        /* Placing an attribute works as setting it on the owning element */
        HRESULT
        Place(
            _In_opt_ wdxd::IXmlNode *Node,
            _In_ bool ByNamespace,
            _Out_ wdxd::IXmlNode **Previous)
        {
            rt::ComPtr<wdxd::IXmlAttribute> Attribute;
            rt::ComPtr<wdxd::IXmlAttribute> Replaced;
            rt::ComPtr<wdxd::IXmlElement> Owner;
            XNode *Source;
            HRESULT Status;

            if (!Previous)
                return E_POINTER;
            *Previous = nullptr;
            Source = XmlSourceOf(Node);
            if (!Source || Source->Type != wdxd::NodeType_AttributeNode)
                return E_INVALIDARG;
            if (Source->Tree != m_Content.Tree())
                return XmlWrongDocument;

            {
                XmlItems::Guard Lock(m_Content.Locked());

                if (m_Content.Kind() != XmlItems::MapAttributes)
                    return XNodeIsReadOnly(m_Content.Root()) ? XmlNodeReadOnly : E_INVALIDARG;
                Status = XmlWrapAs(m_Content.Root(), Owner.Put());
                if (FAILED(Status))
                    return Status;
            }

            Status = Node->QueryInterface(__uuidof(wdxd::IXmlAttribute), Attribute.PutVoid());
            if (SUCCEEDED(Status))
            {
                if (ByNamespace)
                    Status = Owner->SetAttributeNodeNS(Attribute.Get(), Replaced.Put());
                else
                    Status = Owner->SetAttributeNode(Attribute.Get(), Replaced.Put());
            }
            if (SUCCEEDED(Status) && Replaced)
                Status = Replaced->QueryInterface(__uuidof(wdxd::IXmlNode), reinterpret_cast<void **>(Previous));
            return Status;
        }
    };

    class XmlDomImplementation final : public rt::Object<XmlDomImplementation, wdxd::IXmlDomImplementation>
    {
    public:
        static constexpr bool WeakReferences = false;
        static const wchar_t *ClassName() { return L"Windows.Data.Xml.Dom.XmlDomImplementation"; }

        /* Feature names compare without case and versions exactly, both up to an embedded null */
        STDMETHODIMP
        HasFeature(
            HSTRING Feature,
            IInspectable *Version,
            boolean *Supported) override
        {
            rt::String Wanted;
            const wchar_t *Asked;
            const wchar_t *Name;
            HRESULT Status;
            bool Match;

            if (!Supported)
                return E_POINTER;
            *Supported = FALSE;
            if (rt::HasEmbeddedNull(Feature))
                return S_OK;
            Status = XmlUnboxString(Version, Wanted.Put());
            if (FAILED(Status))
                return Status;
            if (rt::HasEmbeddedNull(Wanted.Get()))
                return S_OK;

            Asked = Version ? WindowsGetStringRawBuffer(Wanted.Get(), nullptr) : nullptr;
            Name = WindowsGetStringRawBuffer(Feature, nullptr);

            auto Is = [&](const wchar_t *Text) { return Asked && wcscmp(Asked, Text) == 0; };

            if (_wcsicmp(Name, L"XML") == 0 || _wcsicmp(Name, L"DOM") == 0 || _wcsicmp(Name, L"XPath") == 0)
                Match = !Asked || Is(L"1.0");
            else if (_wcsicmp(Name, L"MS-DOM") == 0)
                Match = !Asked || Is(L"1.0") || Is(L"2.0");
            else if (_wcsicmp(Name, L"XSLT") == 0 || _wcsicmp(Name, L"SCHEMA") == 0)
                Match = !Asked || Is(L"0.5") || Is(L"1.0");
            else
                Match = false;

            /* The host widens a VARIANT_BOOL into the result, so true reads as 0xFF */
            *Supported = Match ? static_cast<boolean>(0xFF) : FALSE;
            return S_OK;
        }
    };
}

HRESULT
XmlCreateNodeList(
    _In_ XNode *Root,
    _In_ XListKind Kind,
    _In_ std::wstring_view Name,
    _Outptr_ wdxd::IXmlNodeList **List)
{
    XmlNodeList *Created = new (std::nothrow) XmlNodeList();

    *List = nullptr;
    if (!Created)
        return E_OUTOFMEMORY;
    return XmlTry([&]() -> HRESULT {
        rt::ComPtr<XmlNodeList> Held = rt::Adopt(Created);

        Held->Content().Live(Root, static_cast<int>(Kind), Name);
        *List = Held.Detach();
        return S_OK;
    });
}

HRESULT
XmlCreateSnapshot(
    _In_ XTree *Tree,
    _In_ const std::vector<XNode *> &Items,
    _Outptr_ wdxd::IXmlNodeList **List)
{
    XmlNodeList *Created = new (std::nothrow) XmlNodeList();

    *List = nullptr;
    if (!Created)
        return E_OUTOFMEMORY;
    return XmlTry([&]() -> HRESULT {
        rt::ComPtr<XmlNodeList> Held = rt::Adopt(Created);

        Held->Content().Fixed(Tree, Items);
        *List = Held.Detach();
        return S_OK;
    });
}

HRESULT
XmlCreateEmptyList(
    _Outptr_ wdxd::IXmlNodeList **List)
{
    return rt::MakeAs<wdxd::IXmlNodeList>(new (std::nothrow) XmlNodeList(), List);
}

HRESULT
XmlCreateNamedNodeMap(
    _In_ XNode *Owner,
    _In_ XMapKind Kind,
    _Outptr_ wdxd::IXmlNamedNodeMap **Map)
{
    XmlNamedNodeMap *Created = new (std::nothrow) XmlNamedNodeMap();

    *Map = nullptr;
    if (!Created)
        return E_OUTOFMEMORY;
    return XmlTry([&]() -> HRESULT {
        rt::ComPtr<XmlNamedNodeMap> Held = rt::Adopt(Created);

        Held->Content().Live(Owner, 0x100 | static_cast<int>(Kind), {});
        *Map = Held.Detach();
        return S_OK;
    });
}

HRESULT
XmlCreateImplementation(
    _Outptr_ wdxd::IXmlDomImplementation **Implementation)
{
    return rt::MakeAs<wdxd::IXmlDomImplementation>(new (std::nothrow) XmlDomImplementation(), Implementation);
}
