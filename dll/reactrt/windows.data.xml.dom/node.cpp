/*
 * PROJECT:     ReactOS Xml Dom Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Runtime objects of document nodes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "xmldom.hpp"

namespace
{
    struct XmlTypeInfo
    {
        wdxd::NodeType Type;
        const wchar_t *ClassName;
        const IID *Specific[3];
    };

    const XmlTypeInfo XmlTypes[] = {
        { wdxd::NodeType_ElementNode, L"Windows.Data.Xml.Dom.XmlElement", { &__uuidof(wdxd::IXmlElement) } },
        { wdxd::NodeType_AttributeNode, L"Windows.Data.Xml.Dom.XmlAttribute", { &__uuidof(wdxd::IXmlAttribute) } },
        { wdxd::NodeType_TextNode, L"Windows.Data.Xml.Dom.XmlText", { &__uuidof(wdxd::IXmlCharacterData), &__uuidof(wdxd::IXmlText) } },
        { wdxd::NodeType_DataSectionNode,
          L"Windows.Data.Xml.Dom.XmlCDataSection",
          { &__uuidof(wdxd::IXmlCharacterData), &__uuidof(wdxd::IXmlText), &__uuidof(wdxd::IXmlCDataSection) } },
        { wdxd::NodeType_EntityReferenceNode, L"Windows.Data.Xml.Dom.XmlEntityReference", { &__uuidof(wdxd::IXmlEntityReference) } },
        { wdxd::NodeType_EntityNode, L"Windows.Data.Xml.Dom.DtdEntity", { &__uuidof(wdxd::IDtdEntity) } },
        { wdxd::NodeType_ProcessingInstructionNode, L"Windows.Data.Xml.Dom.XmlProcessingInstruction", { &__uuidof(wdxd::IXmlProcessingInstruction) } },
        { wdxd::NodeType_CommentNode, L"Windows.Data.Xml.Dom.XmlComment", { &__uuidof(wdxd::IXmlCharacterData), &__uuidof(wdxd::IXmlComment) } },
        { wdxd::NodeType_DocumentNode, L"Windows.Data.Xml.Dom.XmlDocument", { &__uuidof(wdxd::IXmlDocument) } },
        { wdxd::NodeType_DocumentTypeNode, L"Windows.Data.Xml.Dom.XmlDocumentType", { &__uuidof(wdxd::IXmlDocumentType) } },
        { wdxd::NodeType_DocumentFragmentNode, L"Windows.Data.Xml.Dom.XmlDocumentFragment", { &__uuidof(wdxd::IXmlDocumentFragment) } },
        { wdxd::NodeType_NotationNode, L"Windows.Data.Xml.Dom.DtdNotation", { &__uuidof(wdxd::IDtdNotation) } },
    };

    /* Interfaces only some node types answer */
    const IID *const XmlTypedIids[] = {
        &__uuidof(wdxd::IXmlElement),
        &__uuidof(wdxd::IXmlAttribute),
        &__uuidof(wdxd::IXmlCharacterData),
        &__uuidof(wdxd::IXmlText),
        &__uuidof(wdxd::IXmlCDataSection),
        &__uuidof(wdxd::IXmlComment),
        &__uuidof(wdxd::IXmlProcessingInstruction),
        &__uuidof(wdxd::IXmlDocumentFragment),
        &__uuidof(wdxd::IXmlDocumentType),
        &__uuidof(wdxd::IXmlEntityReference),
        &__uuidof(wdxd::IDtdEntity),
        &__uuidof(wdxd::IDtdNotation),
        &__uuidof(wdxd::IXmlDocument),
        &__uuidof(wdxd::IXmlDocumentIO),
        &__uuidof(wdxd::IXmlDocumentIO2),
    };

    const XmlTypeInfo &
    XmlTypeOf(
        _In_ wdxd::NodeType Type)
    {
        for (const XmlTypeInfo &Info : XmlTypes)
        {
            if (Info.Type == Type)
                return Info;
        }
        return XmlTypes[0];
    }

    bool
    XmlTypeAnswers(
        _In_ wdxd::NodeType Type,
        _In_ REFIID Iid)
    {
        const XmlTypeInfo &Info = XmlTypeOf(Type);

        if (Type == wdxd::NodeType_DocumentNode && (IsEqualIID(Iid, __uuidof(wdxd::IXmlDocumentIO)) || IsEqualIID(Iid, __uuidof(wdxd::IXmlDocumentIO2))))
            return true;
        for (const IID *Specific : Info.Specific)
        {
            if (Specific && IsEqualIID(Iid, *Specific))
                return true;
        }
        return false;
    }

    bool
    XmlIsCharacterData(
        _In_ const XNode *Node)
    {
        return Node->Type == wdxd::NodeType_TextNode || Node->Type == wdxd::NodeType_DataSectionNode || Node->Type == wdxd::NodeType_CommentNode;
    }

    /* Whether a node of type Child may sit directly below a node of type Parent */
    bool
    XmlChildAllowed(
        _In_ wdxd::NodeType Parent,
        _In_ wdxd::NodeType Child)
    {
        switch (Parent)
        {
        case wdxd::NodeType_DocumentNode:
            return Child == wdxd::NodeType_ElementNode || Child == wdxd::NodeType_ProcessingInstructionNode || Child == wdxd::NodeType_CommentNode ||
                   Child == wdxd::NodeType_DocumentTypeNode;
        case wdxd::NodeType_ElementNode:
        case wdxd::NodeType_DocumentFragmentNode:
        case wdxd::NodeType_EntityReferenceNode:
        case wdxd::NodeType_EntityNode:
            return Child == wdxd::NodeType_ElementNode || Child == wdxd::NodeType_TextNode || Child == wdxd::NodeType_DataSectionNode ||
                   Child == wdxd::NodeType_EntityReferenceNode || Child == wdxd::NodeType_ProcessingInstructionNode ||
                   Child == wdxd::NodeType_CommentNode;
        default:
            return false;
        }
    }

    HRESULT
    XmlCopyString(
        _In_ std::wstring_view Text,
        _Out_ HSTRING *Out)
    {
        return WindowsCreateString(Text.data(), static_cast<UINT32>(Text.size()), Out);
    }

    /* Strings handed out empty come back as null, as InnerText reports them */
    HRESULT
    XmlCopyStringOrNull(
        _In_ std::wstring_view Text,
        _Out_ HSTRING *Out)
    {
        *Out = nullptr;
        if (Text.empty())
            return S_OK;
        return XmlCopyString(Text, Out);
    }
}

XmlNode::XmlNode(
    _In_ XTreeRef Tree,
    _In_ XNode *Node) noexcept : m_Tree(std::move(Tree)), m_Node(Node)
{
}

/* Called with one reference held; the node keeps its object only while someone else holds it too */
void
XmlNode::FinalRelease()
{
    XLock Lock(m_Tree->Lock);

    AddRef();
    if (Release() != 1)
        return;
    m_Node->Wrapper = nullptr;
    XNodeUnpin(m_Node);
}

/* Hands out the node's object, making one if needed; on failure a node nobody holds is freed */
HRESULT
XmlWrap(
    _In_ XNode *Node,
    _In_ REFIID Iid,
    _Outptr_result_maybenull_ void **Out)
{
    XTree *Tree = Node->Tree;
    XLock Lock(Tree->Lock);
    XmlNode *Created;
    HRESULT Status;

    *Out = nullptr;
    if (Node->Wrapper)
        return Node->Wrapper->QueryInterface(Iid, Out);

    Created = new (std::nothrow) XmlNode(Tree->shared_from_this(), Node);
    if (!Created)
    {
        XNodeReclaim(Node);
        return E_OUTOFMEMORY;
    }
    Node->Wrapper = Created;
    XNodePin(Node);

    Status = Created->QueryInterface(Iid, Out);
    Created->Release();
    return Status;
}

XNode *
XmlSourceOf(
    _In_opt_ IUnknown *Object)
{
    rt::ComPtr<IXmlNodeSource> Source;

    if (!Object || FAILED(Object->QueryInterface(__uuidof(IXmlNodeSource), Source.PutVoid())))
        return nullptr;
    return Source->Source();
}

HRESULT
XmlBoxString(
    _In_ std::wstring_view Text,
    _Outptr_result_maybenull_ IInspectable **Value)
{
    rt::ComPtr<wf::IPropertyValueStatics> Statics;
    rt::String Boxed;
    HRESULT Status;

    *Value = nullptr;
    Status = RoGetActivationFactory(rt::StringReference(L"Windows.Foundation.PropertyValue").Get(), __uuidof(wf::IPropertyValueStatics), Statics.PutVoid());
    if (SUCCEEDED(Status))
        Status = Boxed.Set(Text);
    if (SUCCEEDED(Status))
        Status = Statics->CreateString(Boxed.Get(), Value);
    return Status;
}

/* S_FALSE with a null string for a null value; a value that is not a property value is a type mismatch */
HRESULT
XmlUnboxString(
    _In_opt_ IInspectable *Value,
    _Out_ HSTRING *Text)
{
    rt::ComPtr<wf::IPropertyValue> Property;

    *Text = nullptr;
    if (!Value)
        return S_FALSE;
    if (FAILED(Value->QueryInterface(__uuidof(wf::IPropertyValue), Property.PutVoid())))
        return TYPE_E_TYPEMISMATCH;
    return Property->GetString(Text);
}

STDMETHODIMP
XmlNode::QueryInterface(
    REFIID Iid,
    void **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;

    for (const IID *Typed : XmlTypedIids)
    {
        if (IsEqualIID(Iid, *Typed) && !XmlTypeAnswers(m_Node->Type, Iid))
            return E_NOINTERFACE;
    }
    return Object::QueryInterface(Iid, Result);
}

STDMETHODIMP
XmlNode::GetIids(
    ULONG *Count,
    IID **Iids)
{
    const XmlTypeInfo &Info = XmlTypeOf(m_Node->Type);
    IID List[6] = { __uuidof(wdxd::IXmlNode), __uuidof(wdxd::IXmlNodeSerializer), __uuidof(wdxd::IXmlNodeSelector) };
    size_t Total = 3;

    if (!Count || !Iids)
        return E_POINTER;
    for (const IID *Specific : Info.Specific)
    {
        if (Specific)
            List[Total++] = *Specific;
    }
    return rt::CopyIids(std::span<const IID>(List, Total), Count, Iids);
}

STDMETHODIMP
XmlNode::GetRuntimeClassName(
    HSTRING *ClassName)
{
    return rt::MakeString(XmlTypeOf(m_Node->Type).ClassName, ClassName);
}

STDMETHODIMP_(XNode *)
XmlNode::Source()
{
    return m_Node;
}

/* IXmlNode */

STDMETHODIMP
XmlNode::get_NodeValue(
    IInspectable **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    return XmlTry([&]() -> HRESULT {
        std::wstring Text;
        {
            XLock Lock(m_Tree->Lock);
            if (!XNodeHasValue(m_Node))
                return S_OK;
            Text = m_Node->Value;
        }
        return XmlBoxString(Text, Value);
    });
}

STDMETHODIMP
XmlNode::put_NodeValue(
    IInspectable *Value)
{
    rt::String Text;
    HRESULT Status;

    if (!XNodeHasValue(m_Node))
        return E_INVALIDARG;
    {
        XLock Lock(m_Tree->Lock);
        if (XNodeIsReadOnly(m_Node))
            return XmlNodeReadOnly;
    }
    Status = XmlUnboxString(Value, Text.Put());
    if (FAILED(Status))
        return E_INVALIDARG;
    return PutText(Text.View());
}

STDMETHODIMP
XmlNode::get_NodeType(
    wdxd::NodeType *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = m_Node->Type;
    return S_OK;
}

STDMETHODIMP
XmlNode::get_NodeName(
    HSTRING *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    return XmlTry([&]() -> HRESULT {
        XLock Lock(m_Tree->Lock);
        return XmlCopyString(XNodeName(m_Node), Value);
    });
}

STDMETHODIMP
XmlNode::get_ParentNode(
    wdxd::IXmlNode **Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlWrapAs(m_Node->Parent, Value);
}

STDMETHODIMP
XmlNode::get_ChildNodes(
    wdxd::IXmlNodeList **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;
    XLock Lock(m_Tree->Lock);
    return XmlCreateNodeList(m_Node, XListKind::Children, {}, Value);
}

STDMETHODIMP
XmlNode::get_FirstChild(
    wdxd::IXmlNode **Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlWrapAs(m_Node->FirstChild, Value);
}

STDMETHODIMP
XmlNode::get_LastChild(
    wdxd::IXmlNode **Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlWrapAs(m_Node->LastChild, Value);
}

STDMETHODIMP
XmlNode::get_PreviousSibling(
    wdxd::IXmlNode **Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlWrapAs(m_Node->Prev, Value);
}

STDMETHODIMP
XmlNode::get_NextSibling(
    wdxd::IXmlNode **Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlWrapAs(m_Node->Next, Value);
}

STDMETHODIMP
XmlNode::get_Attributes(
    wdxd::IXmlNamedNodeMap **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;
    if (m_Node->Type != wdxd::NodeType_ElementNode)
        return S_OK;
    XLock Lock(m_Tree->Lock);
    return XmlCreateNamedNodeMap(m_Node, XMapKind::Attributes, Value);
}

STDMETHODIMP
XmlNode::HasChildNodes(
    boolean *Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    *Value = m_Node->FirstChild != nullptr;
    return S_OK;
}

STDMETHODIMP
XmlNode::get_OwnerDocument(
    wdxd::IXmlDocument **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;
    if (m_Node->Type == wdxd::NodeType_DocumentNode)
        return S_OK;
    XLock Lock(m_Tree->Lock);
    return XmlWrapAs(m_Tree->Document, Value);
}

/* Shared checks and work of InsertBefore, AppendChild and ReplaceChild */
HRESULT
XmlNode::MoveChild(
    _In_ wdxd::IXmlNode *NewChild,
    _In_opt_ wdxd::IXmlNode *ReferenceChild,
    _In_ bool Replace)
{
    XNode *Child = XmlSourceOf(NewChild);
    XNode *Reference = nullptr;
    std::vector<XNode *> Moving;

    if (!Child)
        return E_INVALIDARG;
    if (ReferenceChild)
    {
        Reference = XmlSourceOf(ReferenceChild);
        if (!Reference)
            return E_INVALIDARG;
    }

    XLock Lock(m_Tree->Lock);

    if (Child->Tree != m_Tree.get())
        return XmlWrongDocument;
    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;
    if (Reference && Reference->Parent != m_Node)
        return XmlNotFound;
    if (Child->Type == wdxd::NodeType_DocumentNode)
        return XmlDocumentNotMovable;
    if (XNodeContains(Child, m_Node))
        return XmlBadHierarchy;

    return XmlTry([&]() -> HRESULT {
        if (Child->Type == wdxd::NodeType_DocumentFragmentNode)
        {
            for (XNode *Item = Child->FirstChild; Item; Item = Item->Next)
                Moving.push_back(Item);
        }
        else
        {
            Moving.push_back(Child);
        }

        for (const XNode *Item : Moving)
        {
            if (Item->Type == wdxd::NodeType_AttributeNode || !XmlChildAllowed(m_Node->Type, Item->Type))
                return XmlBadHierarchy;
        }

        /* A document holds one element at most, counting what stays after the move */
        if (m_Node->Type == wdxd::NodeType_DocumentNode)
        {
            size_t Elements = 0;

            for (const XNode *Item = m_Node->FirstChild; Item; Item = Item->Next)
            {
                if (Item->Type != wdxd::NodeType_ElementNode || Item == Child || (Replace && Item == Reference))
                    continue;
                Elements++;
            }
            for (const XNode *Item : Moving)
            {
                if (Item->Type == wdxd::NodeType_ElementNode)
                    Elements++;
            }
            if (Elements > 1)
                return XmlManyRoots;
        }

        if (Child == Reference)
            return S_OK;

        for (XNode *Item : Moving)
        {
            XNode *Previous = XNodeUp(Item);

            XNodeDetach(Item);
            XNodeInsert(m_Node, Item, Reference);
            if (Previous && Previous != Child)
                XNodeReclaim(Previous);
        }
        if (Replace && Reference)
            XNodeDetach(Reference);
        return S_OK;
    });
}

STDMETHODIMP
XmlNode::InsertBefore(
    wdxd::IXmlNode *NewChild,
    wdxd::IXmlNode *ReferenceChild,
    wdxd::IXmlNode **Inserted)
{
    HRESULT Status;

    if (!Inserted)
        return E_POINTER;
    *Inserted = nullptr;
    if (!NewChild)
        return E_INVALIDARG;

    Status = MoveChild(NewChild, ReferenceChild, false);
    if (FAILED(Status))
        return Status;
    NewChild->AddRef();
    *Inserted = NewChild;
    return S_OK;
}

STDMETHODIMP
XmlNode::ReplaceChild(
    wdxd::IXmlNode *NewChild,
    wdxd::IXmlNode *ReferenceChild,
    wdxd::IXmlNode **Previous)
{
    HRESULT Status;

    if (!Previous)
        return E_POINTER;
    *Previous = nullptr;
    if (!NewChild || !ReferenceChild)
        return E_INVALIDARG;

    Status = MoveChild(NewChild, ReferenceChild, true);
    if (FAILED(Status))
        return Status;
    ReferenceChild->AddRef();
    *Previous = ReferenceChild;
    return S_OK;
}

STDMETHODIMP
XmlNode::RemoveChild(
    wdxd::IXmlNode *Child,
    wdxd::IXmlNode **Removed)
{
    XNode *Node;

    if (!Removed)
        return E_POINTER;
    *Removed = nullptr;
    Node = XmlSourceOf(Child);
    if (!Node || Node->Type == wdxd::NodeType_AttributeNode)
        return E_INVALIDARG;

    {
        XLock Lock(m_Tree->Lock);

        if (XNodeIsReadOnly(m_Node))
            return XmlNodeReadOnly;
        if (Node->Parent != m_Node)
            return XmlNotFound;
        XNodeDetach(Node);
    }
    Child->AddRef();
    *Removed = Child;
    return S_OK;
}

STDMETHODIMP
XmlNode::AppendChild(
    wdxd::IXmlNode *NewChild,
    wdxd::IXmlNode **Appended)
{
    return InsertBefore(NewChild, nullptr, Appended);
}

STDMETHODIMP
XmlNode::CloneNode(
    boolean Deep,
    wdxd::IXmlNode **Clone)
{
    if (!Clone)
        return E_POINTER;
    *Clone = nullptr;

    XLock Lock(m_Tree->Lock);

    if (m_Node->Type == wdxd::NodeType_DocumentNode)
    {
        XTreeRef Copy;
        HRESULT Status = XTreeCreate(&Copy);

        if (FAILED(Status))
            return Status;
        Copy->KeepSpace = m_Tree->KeepSpace;
        if (Deep)
        {
            for (const XNode *Child = m_Node->FirstChild; Child; Child = Child->Next)
            {
                XNode *Item = XNodeClone(Child, Copy.get(), true);

                if (!Item)
                    return E_OUTOFMEMORY;
                XNodeInsert(Copy->Document, Item, nullptr);
            }
        }
        return XmlWrapAs(Copy->Document, Clone);
    }

    XNode *Item = XNodeClone(m_Node, m_Tree.get(), Deep != FALSE);

    if (!Item)
        return E_OUTOFMEMORY;
    return XmlWrapAs(Item, Clone);
}

STDMETHODIMP
XmlNode::get_NamespaceUri(
    IInspectable **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    return XmlTry([&]() -> HRESULT {
        std::wstring Uri;
        {
            XLock Lock(m_Tree->Lock);
            if (m_Node->Type != wdxd::NodeType_ElementNode && m_Node->Type != wdxd::NodeType_AttributeNode)
                return S_OK;
            Uri = m_Node->Uri;
        }
        if (Uri.empty())
            return S_OK;
        return XmlBoxString(Uri, Value);
    });
}

STDMETHODIMP
XmlNode::get_LocalName(
    IInspectable **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    return XmlTry([&]() -> HRESULT {
        std::wstring Local;
        {
            XLock Lock(m_Tree->Lock);
            if ((m_Node->Type != wdxd::NodeType_ElementNode && m_Node->Type != wdxd::NodeType_AttributeNode) || !m_Node->Namespaced)
                return S_OK;
            Local = XNodeLocalName(m_Node);
        }
        return XmlBoxString(Local, Value);
    });
}

STDMETHODIMP
XmlNode::get_Prefix(
    IInspectable **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    return XmlTry([&]() -> HRESULT {
        std::wstring Prefix;
        {
            XLock Lock(m_Tree->Lock);
            Prefix = XNodePrefix(m_Node);
        }
        if (Prefix.empty())
            return S_OK;
        return XmlBoxString(Prefix, Value);
    });
}

namespace
{
    /* Replaces each run of two or more adjacent text nodes with one new node; CDATA sections stay apart */
    void
    XmlNormalize(
        _In_ XNode *Node)
    {
        XNode *Child = Node->FirstChild;

        while (Child)
        {
            if (Child->Type == wdxd::NodeType_ElementNode)
                XmlNormalize(Child);

            if (Child->Type != wdxd::NodeType_TextNode || !Child->Next || Child->Next->Type != wdxd::NodeType_TextNode)
            {
                Child = Child->Next;
                continue;
            }

            XNode *Joined = XNodeNew(Node->Tree, wdxd::NodeType_TextNode);
            if (!Joined)
                throw std::bad_alloc();
            XNodeInsert(Node, Joined, Child);
            while (Child && Child->Type == wdxd::NodeType_TextNode)
            {
                XNode *Next = Child->Next;

                Joined->Value += Child->Value;
                XNodeDetach(Child);
                XNodeReclaim(Child);
                Child = Next;
            }
        }
    }
}

STDMETHODIMP
XmlNode::Normalize()
{
    XLock Lock(m_Tree->Lock);

    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;
    if (m_Node->Type != wdxd::NodeType_ElementNode && m_Node->Type != wdxd::NodeType_DocumentNode &&
        m_Node->Type != wdxd::NodeType_DocumentFragmentNode)
    {
        return S_OK;
    }
    return XmlTry([&]() -> HRESULT {
        XmlNormalize(m_Node);
        return S_OK;
    });
}

STDMETHODIMP
XmlNode::put_Prefix(
    IInspectable *Value)
{
    rt::String Prefix;
    HRESULT Status;

    Status = XmlUnboxString(Value, Prefix.Put());
    if (FAILED(Status))
        return Status;
    if (Value && Prefix.Empty())
        return E_INVALIDARG;
    if (m_Node->Type != wdxd::NodeType_ElementNode && m_Node->Type != wdxd::NodeType_AttributeNode)
        return E_INVALIDARG;

    XLock Lock(m_Tree->Lock);
    const std::wstring_view Wanted = Prefix.View();

    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;
    if (!Wanted.empty() && !XmlIsNcName(Wanted))
        return XmlBadName;
    if (m_Node->Uri.empty())
        return XmlBadNamespace;
    if (m_Node->Type == wdxd::NodeType_AttributeNode)
    {
        if (Wanted.empty())
            return E_INVALIDARG;
        if (XNodePrefix(m_Node) == L"xmlns")
            return XmlBadNamespace;
    }

    return XmlTry([&]() -> HRESULT {
        std::wstring Name(Wanted);

        if (!Name.empty())
            Name += L':';
        Name += XNodeLocalName(m_Node);
        if (Wanted == L"xml" && m_Node->Uri != XmlNamespaceXml)
            return XmlBadNamespace;
        if (Wanted == L"xmlns" && m_Node->Uri != XmlNamespaceXmlns)
            return XmlBadNamespace;
        m_Node->Name = std::move(Name);
        m_Tree->Version++;
        return S_OK;
    });
}

/* IXmlNodeSerializer */

STDMETHODIMP
XmlNode::GetXml(
    HSTRING *Xml)
{
    if (!Xml)
        return E_POINTER;
    *Xml = nullptr;

    return XmlTry([&]() -> HRESULT {
        std::wstring Text;
        {
            XLock Lock(m_Tree->Lock);
            XmlWrite(m_Node, Text);
        }
        return XmlCopyString(Text, Xml);
    });
}

STDMETHODIMP
XmlNode::get_InnerText(
    HSTRING *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    return XmlTry([&]() -> HRESULT {
        std::wstring Text;
        {
            XLock Lock(m_Tree->Lock);
            XNodeGatherText(m_Node, Text);
        }
        return XmlCopyStringOrNull(Text, Value);
    });
}

STDMETHODIMP
XmlNode::put_InnerText(
    HSTRING Value)
{
    if (!XmlTextIsValid(rt::View(Value)))
        return E_FAIL;
    return PutText(rt::View(Value));
}

/* Text replacement shared by InnerText, NodeValue and Data */
HRESULT
XmlNode::PutText(
    _In_ std::wstring_view Text)
{
    XLock Lock(m_Tree->Lock);

    switch (m_Node->Type)
    {
    case wdxd::NodeType_DocumentNode:
    case wdxd::NodeType_DocumentTypeNode:
    case wdxd::NodeType_DocumentFragmentNode:
    case wdxd::NodeType_NotationNode:
        return E_INVALIDARG;
    default:
        break;
    }
    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;

    return XmlTry([&]() -> HRESULT {
        std::wstring Folded = XmlFoldBreaks(Text);

        if (m_Node->Type != wdxd::NodeType_ElementNode)
        {
            m_Node->Value = std::move(Folded);
            m_Tree->Version++;
            return S_OK;
        }

        XNode *Child = nullptr;
        if (!Folded.empty())
        {
            Child = XNodeNew(m_Tree.get(), wdxd::NodeType_TextNode);
            if (!Child)
                return E_OUTOFMEMORY;
            Child->Value = std::move(Folded);
        }
        XNodeClearChildren(m_Node);
        if (Child)
            XNodeInsert(m_Node, Child, nullptr);
        else
            m_Tree->Version++;
        return S_OK;
    });
}

/* IXmlNodeSelector */

namespace
{
    using XmlNamespacePair = wfc::IKeyValuePair<HSTRING, IInspectable *>;
    using XmlNamespaceIterable = wfc::IIterable<XmlNamespacePair *>;
    using XmlNamespaceIterator = wfc::IIterator<XmlNamespacePair *>;

    /* Selection namespaces given as a map become declarations; anything else must be a string of them */
    HRESULT
    XmlNamespaceText(
        _In_ IInspectable *Namespaces,
        _Out_ std::wstring &Text)
    {
        rt::ComPtr<XmlNamespaceIterable> Map;
        rt::ComPtr<XmlNamespaceIterator> Cursor;
        boolean Has = FALSE;
        HRESULT Status;

        Text.clear();
        if (FAILED(Namespaces->QueryInterface(__uuidof(XmlNamespaceIterable), Map.PutVoid())))
        {
            rt::String Declarations;

            Status = XmlUnboxString(Namespaces, Declarations.Put());
            if (FAILED(Status))
                return Status;
            Text = Declarations.View();
            return S_OK;
        }

        Status = Map->First(Cursor.Put());
        if (SUCCEEDED(Status))
            Status = Cursor->get_HasCurrent(&Has);
        while (SUCCEEDED(Status) && Has)
        {
            rt::ComPtr<XmlNamespacePair> Pair;
            rt::ComPtr<IInspectable> Boxed;
            rt::String Key;
            rt::String Uri;

            Status = Cursor->get_Current(Pair.Put());
            if (SUCCEEDED(Status))
                Status = Pair->get_Key(Key.Put());
            if (SUCCEEDED(Status))
                Status = Pair->get_Value(Boxed.Put());
            if (SUCCEEDED(Status))
                Status = XmlUnboxString(Boxed.Get(), Uri.Put());
            if (FAILED(Status))
                break;

            if (!Text.empty())
                Text += L' ';
            Text += L"xmlns";
            if (!Key.Empty())
            {
                Text += L':';
                Text += Key.View();
            }
            Text += L"='";
            Text += Uri.View();
            Text += L'\'';
            Status = Cursor->MoveNext(&Has);
        }
        return FAILED(Status) ? Status : S_OK;
    }
}

HRESULT
XmlNode::Select(
    _In_ HSTRING XPath,
    _In_opt_ IInspectable *Namespaces,
    _In_ bool UseNamespaces,
    _In_ bool FirstOnly,
    _Out_ std::vector<XNode *> &Result)
{
    return XmlTry([&]() -> HRESULT {
        std::wstring Declarations;
        HRESULT Status;

        if (rt::HasEmbeddedNull(XPath))
            return E_FAIL;
        if (UseNamespaces && Namespaces)
        {
            Status = XmlNamespaceText(Namespaces, Declarations);
            if (FAILED(Status))
                return Status;
        }

        XLock Lock(m_Tree->Lock);
        return XPathSelect(m_Node, rt::View(XPath), Declarations, FirstOnly, Result);
    });
}

STDMETHODIMP
XmlNode::SelectSingleNode(
    HSTRING XPath,
    wdxd::IXmlNode **Node)
{
    return SelectSingleNodeNS(XPath, nullptr, Node);
}

STDMETHODIMP
XmlNode::SelectNodes(
    HSTRING XPath,
    wdxd::IXmlNodeList **Nodes)
{
    return SelectNodesNS(XPath, nullptr, Nodes);
}

STDMETHODIMP
XmlNode::SelectSingleNodeNS(
    HSTRING XPath,
    IInspectable *Namespaces,
    wdxd::IXmlNode **Node)
{
    std::vector<XNode *> Found;
    HRESULT Status;

    if (!Node)
        return E_POINTER;
    *Node = nullptr;

    Status = Select(XPath, Namespaces, true, true, Found);
    if (FAILED(Status))
        return Status;
    XLock Lock(m_Tree->Lock);
    return XmlWrapAs(Found.empty() ? nullptr : Found.front(), Node);
}

STDMETHODIMP
XmlNode::SelectNodesNS(
    HSTRING XPath,
    IInspectable *Namespaces,
    wdxd::IXmlNodeList **Nodes)
{
    std::vector<XNode *> Found;
    HRESULT Status;

    if (!Nodes)
        return E_POINTER;
    *Nodes = nullptr;

    Status = Select(XPath, Namespaces, true, false, Found);
    if (FAILED(Status))
        return Status;
    XLock Lock(m_Tree->Lock);
    return XmlCreateSnapshot(m_Tree.get(), Found, Nodes);
}

/* IXmlElement */

STDMETHODIMP
XmlNode::get_TagName(
    HSTRING *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    return XmlTry([&]() -> HRESULT {
        XLock Lock(m_Tree->Lock);
        return XmlCopyString(m_Node->Name, Value);
    });
}

STDMETHODIMP
XmlNode::GetAttribute(
    HSTRING Name,
    HSTRING *Value)
{
    const XNode *Attribute;

    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    XLock Lock(m_Tree->Lock);
    Attribute = XNodeFindAttribute(m_Node, rt::View(Name));
    if (!Attribute)
        return S_OK;
    return XmlCopyString(Attribute->Value, Value);
}

namespace
{
    /* Attribute made by name alone; namespace declarations still get their namespace */
    XNode *
    XmlNewAttribute(
        _In_ XTree *Tree,
        _In_ std::wstring_view Name)
    {
        XNode *Attribute = XNodeNew(Tree, wdxd::NodeType_AttributeNode);

        if (!Attribute)
            return nullptr;
        try
        {
            Attribute->Name = Name;
            if (Name == L"xmlns" || Name.substr(0, 6) == L"xmlns:")
                Attribute->Uri = XmlNamespaceXmlns;
        }
        catch (...)
        {
            XNodeFree(Attribute);
            return nullptr;
        }
        return Attribute;
    }
}

STDMETHODIMP
XmlNode::SetAttribute(
    HSTRING Name,
    HSTRING Value)
{
    const std::wstring_view Wanted = rt::View(Name);
    XNode *Attribute;
    HRESULT Status;

    XLock Lock(m_Tree->Lock);

    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;

    Attribute = XNodeFindAttribute(m_Node, Wanted);
    if (Attribute)
    {
        if (XNodeIsReadOnly(Attribute))
            return XmlNodeReadOnly;
        return XmlTry([&]() -> HRESULT {
            Attribute->Value = XmlFoldBreaks(rt::View(Value));
            m_Tree->Version++;
            return S_OK;
        });
    }

    Status = XmlCheckName(Wanted);
    if (FAILED(Status))
        return Status;
    Attribute = XmlNewAttribute(m_Tree.get(), Wanted);
    if (!Attribute)
        return E_OUTOFMEMORY;
    Status = XmlTry([&]() -> HRESULT {
        Attribute->Value = XmlFoldBreaks(rt::View(Value));
        return S_OK;
    });
    if (FAILED(Status))
    {
        XNodeFree(Attribute);
        return Status;
    }
    XNodeAddAttribute(m_Node, Attribute, m_Node->Attributes.size());
    return S_OK;
}

STDMETHODIMP
XmlNode::RemoveAttribute(
    HSTRING Name)
{
    XNode *Attribute;

    XLock Lock(m_Tree->Lock);

    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;
    Attribute = XNodeFindAttribute(m_Node, rt::View(Name));
    if (!Attribute)
        return S_OK;
    XNodeDetach(Attribute);
    XNodeReclaim(Attribute);
    return S_OK;
}

STDMETHODIMP
XmlNode::GetAttributeNode(
    HSTRING Name,
    wdxd::IXmlAttribute **Attribute)
{
    if (!Attribute)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlWrapAs(XNodeFindAttribute(m_Node, rt::View(Name)), Attribute);
}

HRESULT
XmlNode::PlaceAttribute(
    _In_ wdxd::IXmlAttribute *Attribute,
    _In_ bool ByNamespace,
    _Out_ wdxd::IXmlAttribute **Previous)
{
    XNode *Node;
    XNode *Existing;
    size_t Index;
    HRESULT Status;

    if (!ByNamespace && !Previous)
        return E_POINTER;
    if (!Attribute)
        return E_INVALIDARG;
    if (!Previous)
        return E_POINTER;
    *Previous = nullptr;

    Node = XmlSourceOf(Attribute);
    if (!Node || Node->Type != wdxd::NodeType_AttributeNode)
        return E_INVALIDARG;

    XLock Lock(m_Tree->Lock);

    if (Node->Tree != m_Tree.get())
        return XmlWrongDocument;
    if (Node->Owner && Node->Owner != m_Node)
        return XmlAttributeOwned;
    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;
    if (Node->Owner == m_Node)
        return S_OK;

    if (ByNamespace)
        Existing = XNodeFindAttributeNS(m_Node, XNodeLocalName(Node), Node->Uri);
    else
        Existing = XNodeFindAttribute(m_Node, Node->Name);

    Index = m_Node->Attributes.size();
    if (Existing)
    {
        Status = XmlWrapAs(Existing, Previous);
        if (FAILED(Status))
            return Status;
        for (Index = 0; Index < m_Node->Attributes.size(); Index++)
        {
            if (m_Node->Attributes[Index] == Existing)
                break;
        }
        XNodeDetach(Existing);
    }

    Status = XmlTry([&]() -> HRESULT {
        XNodeAddAttribute(m_Node, Node, Index);
        return S_OK;
    });
    if (FAILED(Status) && *Previous)
    {
        (*Previous)->Release();
        *Previous = nullptr;
    }
    return Status;
}

STDMETHODIMP
XmlNode::SetAttributeNode(
    wdxd::IXmlAttribute *Attribute,
    wdxd::IXmlAttribute **Previous)
{
    return PlaceAttribute(Attribute, false, Previous);
}

STDMETHODIMP
XmlNode::RemoveAttributeNode(
    wdxd::IXmlAttribute *Attribute,
    wdxd::IXmlAttribute **Removed)
{
    XNode *Node;

    if (!Removed)
        return E_POINTER;
    *Removed = nullptr;
    Node = XmlSourceOf(Attribute);
    if (!Node || Node->Type != wdxd::NodeType_AttributeNode)
        return E_INVALIDARG;

    {
        XLock Lock(m_Tree->Lock);

        if (Node->Owner != m_Node)
            return XmlNotFound;
        if (XNodeIsReadOnly(m_Node))
            return XmlNodeReadOnly;
        XNodeDetach(Node);
    }
    Attribute->AddRef();
    *Removed = Attribute;
    return S_OK;
}

STDMETHODIMP
XmlNode::GetElementsByTagName(
    HSTRING Name,
    wdxd::IXmlNodeList **Elements)
{
    const std::wstring_view Wanted = rt::View(Name);

    if (!Elements)
        return E_POINTER;
    *Elements = nullptr;
    if (Wanted != L"*" && !XmlIsQName(Wanted))
        return XmlCreateEmptyList(Elements);

    XLock Lock(m_Tree->Lock);
    return XmlCreateNodeList(m_Node, XListKind::Elements, Wanted, Elements);
}

namespace
{
    /* Checks a qualified name against the namespace it is created in */
    HRESULT
    XmlCheckNameInNamespace(
        _In_ std::wstring_view Name,
        _In_ std::wstring_view Uri)
    {
        size_t Colon;
        HRESULT Status;

        if (Name.empty())
            return E_INVALIDARG;
        if ((Name == L"xmlns" || Name.substr(0, 6) == L"xmlns:") && Uri != XmlNamespaceXmlns)
            return XmlBadNamespace;
        Status = XmlCheckName(Name);
        if (FAILED(Status))
            return Status;

        XmlScanQName(Name, &Colon);
        if (Colon == 0)
            return S_OK;
        if (Name.substr(0, Colon) == L"xml")
            return (Uri == XmlNamespaceXml) ? S_OK : XmlBadNamespace;
        if (Name.substr(0, Colon) == L"xmlns")
            return (Uri == XmlNamespaceXmlns) ? S_OK : XmlBadNamespace;
        return Uri.empty() ? XmlBadNamespace : S_OK;
    }
}

STDMETHODIMP
XmlNode::SetAttributeNS(
    IInspectable *NamespaceUri,
    HSTRING QualifiedName,
    HSTRING Value)
{
    const std::wstring_view Name = rt::View(QualifiedName);
    rt::String Uri;
    XNode *Attribute;
    HRESULT Status;

    Status = XmlUnboxString(NamespaceUri, Uri.Put());
    if (FAILED(Status))
        return Status;
    Status = XmlCheckNameInNamespace(Name, Uri.View());
    if (FAILED(Status))
        return Status;

    XLock Lock(m_Tree->Lock);

    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;

    return XmlTry([&]() -> HRESULT {
        size_t Colon;
        std::wstring_view Local;

        XmlScanQName(Name, &Colon);
        Local = Colon ? Name.substr(Colon + 1) : Name;

        Attribute = XNodeFindAttributeNS(m_Node, Local, Uri.View());
        if (Attribute)
        {
            if (XNodeIsReadOnly(Attribute))
                return XmlNodeReadOnly;
            Attribute->Name = Name;
            Attribute->Value = XmlFoldBreaks(rt::View(Value));
            m_Tree->Version++;
            return S_OK;
        }

        Attribute = XNodeNew(m_Tree.get(), wdxd::NodeType_AttributeNode);
        if (!Attribute)
            return E_OUTOFMEMORY;
        try
        {
            Attribute->Name = Name;
            Attribute->Uri = Uri.View();
            Attribute->Value = XmlFoldBreaks(rt::View(Value));
            Attribute->Namespaced = true;
            XNodeAddAttribute(m_Node, Attribute, m_Node->Attributes.size());
        }
        catch (...)
        {
            if (!Attribute->Owner)
                XNodeFree(Attribute);
            throw;
        }
        return S_OK;
    });
}

namespace
{
    XNode *
    XmlFindByNamespace(
        _In_ const XNode *Element,
        _In_opt_ IInspectable *NamespaceUri,
        _In_ HSTRING LocalName)
    {
        rt::String Uri;

        if (WindowsIsStringEmpty(LocalName))
            return nullptr;
        if (FAILED(XmlUnboxString(NamespaceUri, Uri.Put())))
            return nullptr;
        return XNodeFindAttributeNS(Element, rt::View(LocalName), Uri.View());
    }
}

STDMETHODIMP
XmlNode::GetAttributeNS(
    IInspectable *NamespaceUri,
    HSTRING LocalName,
    HSTRING *Value)
{
    const XNode *Attribute;

    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    XLock Lock(m_Tree->Lock);
    Attribute = XmlFindByNamespace(m_Node, NamespaceUri, LocalName);
    if (!Attribute)
        return S_OK;
    return XmlCopyString(Attribute->Value, Value);
}

STDMETHODIMP
XmlNode::RemoveAttributeNS(
    IInspectable *NamespaceUri,
    HSTRING LocalName)
{
    XNode *Attribute;

    XLock Lock(m_Tree->Lock);
    Attribute = XmlFindByNamespace(m_Node, NamespaceUri, LocalName);
    if (Attribute && !XNodeIsReadOnly(m_Node))
    {
        XNodeDetach(Attribute);
        XNodeReclaim(Attribute);
    }
    return S_OK;
}

STDMETHODIMP
XmlNode::SetAttributeNodeNS(
    wdxd::IXmlAttribute *Attribute,
    wdxd::IXmlAttribute **Previous)
{
    return PlaceAttribute(Attribute, true, Previous);
}

STDMETHODIMP
XmlNode::GetAttributeNodeNS(
    IInspectable *NamespaceUri,
    HSTRING LocalName,
    wdxd::IXmlAttribute **Attribute)
{
    if (!Attribute)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlWrapAs(XmlFindByNamespace(m_Node, NamespaceUri, LocalName), Attribute);
}

/* IXmlAttribute and IXmlDocumentType */

STDMETHODIMP
XmlNode::get_Name(
    HSTRING *Value)
{
    return get_NodeName(Value);
}

/* Without DTD defaults every attribute was given explicitly */
STDMETHODIMP
XmlNode::get_Specified(
    boolean *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = TRUE;
    return S_OK;
}

STDMETHODIMP
XmlNode::get_Value(
    HSTRING *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    XLock Lock(m_Tree->Lock);
    return XmlCopyString(m_Node->Value, Value);
}

STDMETHODIMP
XmlNode::put_Value(
    HSTRING Value)
{
    return PutText(rt::View(Value));
}

/* IXmlCharacterData and IXmlProcessingInstruction */

STDMETHODIMP
XmlNode::get_Data(
    HSTRING *Value)
{
    return get_Value(Value);
}

STDMETHODIMP
XmlNode::put_Data(
    HSTRING Value)
{
    return PutText(rt::View(Value));
}

STDMETHODIMP
XmlNode::get_Length(
    UINT32 *Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    *Value = static_cast<UINT32>(m_Node->Value.size());
    return S_OK;
}

STDMETHODIMP
XmlNode::SubstringData(
    UINT32 Offset,
    UINT32 Count,
    HSTRING *Data)
{
    if (!Data)
        return E_POINTER;
    *Data = nullptr;

    XLock Lock(m_Tree->Lock);
    const std::wstring &Text = m_Node->Value;

    if (Offset > INT_MAX || Count > INT_MAX || Offset > Text.size())
        return XmlBadOffset;
    if (Count == 0 || Text.empty())
        return S_OK;
    if (Count > Text.size() - Offset)
        Count = static_cast<UINT32>(Text.size() - Offset);
    return XmlCopyString(std::wstring_view(Text).substr(Offset, Count), Data);
}

/* Replaces Count characters at Offset with Insert, clamping Count to the end of the data */
HRESULT
XmlNode::ChangeText(
    _In_ UINT32 Offset,
    _In_ UINT32 Count,
    _In_ std::wstring_view Insert)
{
    XLock Lock(m_Tree->Lock);
    std::wstring &Text = m_Node->Value;

    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;
    if (Offset > INT_MAX || Offset > Text.size())
        return XmlBadOffset;
    if (Count > Text.size() - Offset)
        Count = static_cast<UINT32>(Text.size() - Offset);

    return XmlTry([&]() -> HRESULT {
        Text.replace(Offset, Count, XmlFoldBreaks(Insert));
        m_Tree->Version++;
        return S_OK;
    });
}

STDMETHODIMP
XmlNode::AppendData(
    HSTRING Data)
{
    UINT32 Length;

    if (WindowsIsStringEmpty(Data))
        return S_OK;
    {
        XLock Lock(m_Tree->Lock);
        Length = static_cast<UINT32>(m_Node->Value.size());
    }
    return ChangeText(Length, 0, rt::View(Data));
}

STDMETHODIMP
XmlNode::InsertData(
    UINT32 Offset,
    HSTRING Data)
{
    if (WindowsIsStringEmpty(Data))
        return S_OK;
    return ChangeText(Offset, 0, rt::View(Data));
}

STDMETHODIMP
XmlNode::DeleteData(
    UINT32 Offset,
    UINT32 Count)
{
    return ChangeText(Offset, Count, {});
}

STDMETHODIMP
XmlNode::ReplaceData(
    UINT32 Offset,
    UINT32 Count,
    HSTRING Data)
{
    return ChangeText(Offset, Count, rt::View(Data));
}

/* IXmlText */

STDMETHODIMP
XmlNode::SplitText(
    UINT32 Offset,
    wdxd::IXmlText **Second)
{
    XNode *Tail;
    HRESULT Status;

    if (!Second)
        return E_POINTER;
    *Second = nullptr;

    XLock Lock(m_Tree->Lock);

    if (XNodeIsReadOnly(m_Node))
        return XmlNodeReadOnly;
    if (Offset > m_Node->Value.size())
        return XmlBadOffset;

    Tail = XNodeNew(m_Tree.get(), m_Node->Type);
    if (!Tail)
        return E_OUTOFMEMORY;
    Status = XmlTry([&]() -> HRESULT {
        Tail->Value = m_Node->Value.substr(Offset);
        return S_OK;
    });
    if (FAILED(Status))
    {
        XNodeFree(Tail);
        return Status;
    }
    Status = XmlWrapAs(Tail, Second);
    if (FAILED(Status))
        return Status;

    m_Node->Value.resize(Offset);
    if (m_Node->Parent)
        XNodeInsert(m_Node->Parent, Tail, m_Node->Next);
    else
        m_Tree->Version++;
    return S_OK;
}

/* IXmlProcessingInstruction */

STDMETHODIMP
XmlNode::get_Target(
    HSTRING *Value)
{
    return get_NodeName(Value);
}

/* IXmlDocumentType */

STDMETHODIMP
XmlNode::get_Entities(
    wdxd::IXmlNamedNodeMap **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;
    XLock Lock(m_Tree->Lock);
    return XmlCreateNamedNodeMap(m_Node, XMapKind::Entities, Value);
}

STDMETHODIMP
XmlNode::get_Notations(
    wdxd::IXmlNamedNodeMap **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;
    XLock Lock(m_Tree->Lock);
    return XmlCreateNamedNodeMap(m_Node, XMapKind::Notations, Value);
}

/* IDtdEntity and IDtdNotation */

namespace
{
    HRESULT
    XmlBoxIdentifier(
        _In_ const XNode *Node,
        _In_ int Which,
        _Outptr_result_maybenull_ IInspectable **Value)
    {
        const XDeclaration *Declaration = Node->Declaration.get();

        *Value = nullptr;
        if (!Declaration)
            return S_OK;
        return XmlTry([&]() -> HRESULT {
            switch (Which)
            {
            case 0:
                return Declaration->HasPublic ? XmlBoxString(Declaration->PublicId, Value) : S_OK;
            case 1:
                return Declaration->HasSystem ? XmlBoxString(Declaration->SystemId, Value) : S_OK;
            default:
                return Declaration->HasNotation ? XmlBoxString(Declaration->NotationName, Value) : S_OK;
            }
        });
    }
}

STDMETHODIMP
XmlNode::get_PublicId(
    IInspectable **Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlBoxIdentifier(m_Node, 0, Value);
}

STDMETHODIMP
XmlNode::get_SystemId(
    IInspectable **Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlBoxIdentifier(m_Node, 1, Value);
}

STDMETHODIMP
XmlNode::get_NotationName(
    IInspectable **Value)
{
    if (!Value)
        return E_POINTER;
    XLock Lock(m_Tree->Lock);
    return XmlBoxIdentifier(m_Node, 2, Value);
}

/* Creates an element, attribute or entity reference for the document, checking its name as the host does */
HRESULT
XmlNode::CreateNamed(
    _In_ wdxd::NodeType Type,
    _In_opt_ IInspectable *NamespaceUri,
    _In_ HSTRING QualifiedName,
    _In_ bool Namespaced,
    _Out_ XNode **Created)
{
    const std::wstring_view Name = rt::View(QualifiedName);
    rt::String Uri;
    XNode *Node;
    HRESULT Status;

    *Created = nullptr;
    if (Namespaced)
    {
        Status = XmlUnboxString(NamespaceUri, Uri.Put());
        if (FAILED(Status))
            return Status;
        Status = XmlCheckNameInNamespace(Name, Uri.View());
        if (FAILED(Status))
            return Status;
    }
    else
    {
        if (Name.empty())
            return E_FAIL;
        if (!XmlIsQName(Name))
            return XmlBadName;
    }

    Node = XNodeNew(m_Tree.get(), Type);
    if (!Node)
        return E_OUTOFMEMORY;
    Status = XmlTry([&]() -> HRESULT {
        Node->Name = Name;
        Node->Namespaced = Namespaced;
        if (Namespaced)
            Node->Uri = Uri.View();
        else if (Type == wdxd::NodeType_AttributeNode && (Name == L"xmlns" || Name.substr(0, 6) == L"xmlns:"))
            Node->Uri = XmlNamespaceXmlns;
        return S_OK;
    });
    if (FAILED(Status))
    {
        XNodeFree(Node);
        return Status;
    }
    *Created = Node;
    return S_OK;
}
