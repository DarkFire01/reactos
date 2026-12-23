/*
 * PROJECT:     ReactOS Xml Dom Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Document trees, node lifetime and name rules
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "xmldom.hpp"

XTree::~XTree()
{
    if (Document)
        XNodeFree(Document);
}

HRESULT
XTreeCreate(
    _Out_ XTreeRef *Tree)
{
    return XmlTry([&]() -> HRESULT {
        XTreeRef Created = std::make_shared<XTree>();

        Created->Document = XNodeNew(Created.get(), wdxd::NodeType_DocumentNode);
        if (!Created->Document)
            return E_OUTOFMEMORY;
        *Tree = std::move(Created);
        return S_OK;
    });
}

XNode *
XNodeNew(
    _In_ XTree *Tree,
    _In_ wdxd::NodeType Type)
{
    XNode *Node = new (std::nothrow) XNode();

    if (!Node)
        return nullptr;
    Node->Type = Type;
    Node->Tree = Tree;
    return Node;
}

/* Frees a whole subtree without recursing, so deep trees cannot exhaust the stack */
void
XNodeFree(
    _In_ XNode *Node)
{
    std::vector<XNode *> Pending;

    try
    {
        Pending.push_back(Node);
        while (!Pending.empty())
        {
            XNode *Current = Pending.back();
            Pending.pop_back();

            for (XNode *Child = Current->FirstChild; Child; Child = Child->Next)
                Pending.push_back(Child);
            for (XNode *Attribute : Current->Attributes)
                Pending.push_back(Attribute);
            for (XNode *Notation : Current->Notations)
                Pending.push_back(Notation);
            delete Current;
        }
    }
    catch (...)
    {
        /* Out of memory for the work list; the rest of the subtree leaks */
    }
}

XNode *
XNodeUp(
    _In_ const XNode *Node)
{
    return Node->Parent ? Node->Parent : Node->Owner;
}

XNode *
XNodeTop(
    _In_ XNode *Node)
{
    while (XNode *Up = XNodeUp(Node))
        Node = Up;
    return Node;
}

bool
XNodeContains(
    _In_ const XNode *Ancestor,
    _In_ const XNode *Node)
{
    for (; Node; Node = XNodeUp(Node))
    {
        if (Node == Ancestor)
            return true;
    }
    return false;
}

void
XNodePin(
    _In_ XNode *Node)
{
    Node->Pins++;
    for (XNode *Current = Node; Current; Current = XNodeUp(Current))
        Current->SubtreePins++;
}

void
XNodeUnpin(
    _In_ XNode *Node)
{
    Node->Pins--;
    for (XNode *Current = Node; Current; Current = XNodeUp(Current))
        Current->SubtreePins--;
    XNodeReclaim(Node);
}

/* Frees the subtree holding Node once it is cut off from the document and nobody holds any of it */
void
XNodeReclaim(
    _In_ XNode *Node)
{
    XNode *Top = XNodeTop(Node);

    if (Top != Top->Tree->Document && Top->SubtreePins == 0)
        XNodeFree(Top);
}

static void
XNodeAddPins(
    _In_ XNode *From,
    _In_ ULONG Count,
    _In_ bool Add)
{
    for (XNode *Current = From; Current; Current = XNodeUp(Current))
    {
        if (Add)
            Current->SubtreePins += Count;
        else
            Current->SubtreePins -= Count;
    }
}

void
XNodeInsert(
    _In_ XNode *Parent,
    _In_ XNode *Child,
    _In_opt_ XNode *Before)
{
    Child->Parent = Parent;
    Child->Next = Before;
    Child->Prev = Before ? Before->Prev : Parent->LastChild;
    if (Child->Prev)
        Child->Prev->Next = Child;
    else
        Parent->FirstChild = Child;
    if (Before)
        Before->Prev = Child;
    else
        Parent->LastChild = Child;

    XNodeAddPins(Parent, Child->SubtreePins, true);
    Parent->Tree->Version++;
}

void
XNodeDetach(
    _In_ XNode *Node)
{
    XNode *Up = XNodeUp(Node);

    if (!Up)
        return;

    if (Node->Parent)
    {
        XNode *Parent = Node->Parent;

        if (Node->Prev)
            Node->Prev->Next = Node->Next;
        else
            Parent->FirstChild = Node->Next;
        if (Node->Next)
            Node->Next->Prev = Node->Prev;
        else
            Parent->LastChild = Node->Prev;
        Node->Parent = nullptr;
        Node->Prev = nullptr;
        Node->Next = nullptr;
    }
    else
    {
        std::vector<XNode *> &List = (Node->Type == wdxd::NodeType_NotationNode) ? Node->Owner->Notations : Node->Owner->Attributes;

        for (size_t Index = 0; Index < List.size(); Index++)
        {
            if (List[Index] == Node)
            {
                List.erase(List.begin() + Index);
                break;
            }
        }
        Node->Owner = nullptr;
    }

    XNodeAddPins(Up, Node->SubtreePins, false);
    Node->Tree->Version++;
}

void
XNodeAddAttribute(
    _In_ XNode *Element,
    _In_ XNode *Attribute,
    _In_ size_t Index)
{
    std::vector<XNode *> &List = (Attribute->Type == wdxd::NodeType_NotationNode) ? Element->Notations : Element->Attributes;

    if (Index > List.size())
        Index = List.size();
    List.insert(List.begin() + Index, Attribute);
    Attribute->Owner = Element;
    XNodeAddPins(Element, Attribute->SubtreePins, true);
    Element->Tree->Version++;
}

XNode *
XNodeFindAttribute(
    _In_ const XNode *Element,
    _In_ std::wstring_view Name)
{
    for (XNode *Attribute : Element->Attributes)
    {
        if (Attribute->Name == Name)
            return Attribute;
    }
    return nullptr;
}

XNode *
XNodeFindAttributeNS(
    _In_ const XNode *Element,
    _In_ std::wstring_view LocalName,
    _In_ std::wstring_view Uri)
{
    for (XNode *Attribute : Element->Attributes)
    {
        if (Attribute->Uri == Uri && XNodeLocalName(Attribute) == LocalName)
            return Attribute;
    }
    return nullptr;
}

static XNode *
XNodeCopyOne(
    _In_ const XNode *Source,
    _In_ XTree *Target)
{
    XNode *Copy = XNodeNew(Target, Source->Type);

    if (!Copy)
        throw std::bad_alloc();
    try
    {
        Copy->Name = Source->Name;
        Copy->Uri = Source->Uri;
        Copy->Value = Source->Value;
        Copy->Namespaced = Source->Namespaced;
        Copy->LongForm = Source->LongForm;
        if (Source->Declaration)
            Copy->Declaration = std::make_unique<XDeclaration>(*Source->Declaration);
    }
    catch (...)
    {
        delete Copy;
        throw;
    }
    return Copy;
}

/* Builds the copy detached; a failure part way frees what was built and throws */
static XNode *
XNodeCopy(
    _In_ const XNode *Source,
    _In_ XTree *Target,
    _In_ bool Deep)
{
    XNode *Copy = XNodeCopyOne(Source, Target);

    try
    {
        for (const XNode *Attribute : Source->Attributes)
        {
            XNode *Item = XNodeCopy(Attribute, Target, true);
            Copy->Attributes.push_back(Item);
            Item->Owner = Copy;
        }
        for (const XNode *Notation : Source->Notations)
        {
            XNode *Item = XNodeCopy(Notation, Target, true);
            Copy->Notations.push_back(Item);
            Item->Owner = Copy;
        }
        if (Deep)
        {
            for (const XNode *Child = Source->FirstChild; Child; Child = Child->Next)
            {
                XNode *Item = XNodeCopy(Child, Target, true);
                Item->Parent = Copy;
                Item->Prev = Copy->LastChild;
                if (Copy->LastChild)
                    Copy->LastChild->Next = Item;
                else
                    Copy->FirstChild = Item;
                Copy->LastChild = Item;
            }
        }
    }
    catch (...)
    {
        XNodeFree(Copy);
        throw;
    }
    return Copy;
}

XNode *
XNodeClone(
    _In_ const XNode *Source,
    _In_ XTree *Target,
    _In_ bool Deep)
{
    try
    {
        return XNodeCopy(Source, Target, Deep);
    }
    catch (...)
    {
        return nullptr;
    }
}

void
XNodeClearChildren(
    _In_ XNode *Node)
{
    while (XNode *Child = Node->FirstChild)
    {
        XNodeDetach(Child);
        XNodeReclaim(Child);
    }
}

std::wstring
XNodeName(
    _In_ const XNode *Node)
{
    switch (Node->Type)
    {
    case wdxd::NodeType_TextNode:
        return L"#text";
    case wdxd::NodeType_DataSectionNode:
        return L"#cdata-section";
    case wdxd::NodeType_CommentNode:
        return L"#comment";
    case wdxd::NodeType_DocumentNode:
        return L"#document";
    case wdxd::NodeType_DocumentFragmentNode:
        return L"#document-fragment";
    default:
        return Node->Name;
    }
}

std::wstring_view
XNodePrefix(
    _In_ const XNode *Node)
{
    std::wstring_view Name = Node->Name;
    size_t Colon;

    if (Node->Type != wdxd::NodeType_ElementNode && Node->Type != wdxd::NodeType_AttributeNode)
        return {};
    Colon = Name.find(L':');
    if (Colon == std::wstring_view::npos)
        return {};
    return Name.substr(0, Colon);
}

std::wstring_view
XNodeLocalName(
    _In_ const XNode *Node)
{
    std::wstring_view Name = Node->Name;
    size_t Colon;

    if (Node->Type != wdxd::NodeType_ElementNode && Node->Type != wdxd::NodeType_AttributeNode)
        return Name;
    Colon = Name.find(L':');
    if (Colon == std::wstring_view::npos)
        return Name;
    return Name.substr(Colon + 1);
}

bool
XNodeHasValue(
    _In_ const XNode *Node)
{
    switch (Node->Type)
    {
    case wdxd::NodeType_TextNode:
    case wdxd::NodeType_DataSectionNode:
    case wdxd::NodeType_CommentNode:
    case wdxd::NodeType_ProcessingInstructionNode:
    case wdxd::NodeType_AttributeNode:
        return true;
    default:
        return false;
    }
}

/* Text of a node as InnerText reports it: character data below containers, the value of leaves */
void
XNodeGatherText(
    _In_ const XNode *Node,
    _Inout_ std::wstring &Text)
{
    switch (Node->Type)
    {
    case wdxd::NodeType_ElementNode:
    case wdxd::NodeType_DocumentNode:
    case wdxd::NodeType_DocumentFragmentNode:
    case wdxd::NodeType_EntityReferenceNode:
    case wdxd::NodeType_EntityNode:
        for (const XNode *Child = Node->FirstChild; Child; Child = Child->Next)
        {
            if (Child->Type == wdxd::NodeType_TextNode || Child->Type == wdxd::NodeType_DataSectionNode)
                Text += Child->Value;
            else if (Child->Type != wdxd::NodeType_CommentNode && Child->Type != wdxd::NodeType_ProcessingInstructionNode)
                XNodeGatherText(Child, Text);
        }
        if (Node->Type == wdxd::NodeType_EntityNode && !Node->FirstChild)
            Text += Node->Value;
        break;
    case wdxd::NodeType_DocumentTypeNode:
    case wdxd::NodeType_NotationNode:
        break;
    default:
        Text += Node->Value;
        break;
    }
}

/* Document types, their declarations, entity references and bound namespace declarations cannot change */
bool
XNodeIsReadOnly(
    _In_ const XNode *Node)
{
    if (Node->ReadOnly)
        return true;

    switch (Node->Type)
    {
    case wdxd::NodeType_DocumentTypeNode:
    case wdxd::NodeType_EntityNode:
    case wdxd::NodeType_NotationNode:
    case wdxd::NodeType_EntityReferenceNode:
        return true;
    case wdxd::NodeType_AttributeNode:
        return Node->Owner && Node->Uri == XmlNamespaceXmlns;
    default:
        return false;
    }
}

bool
XmlIsNameStart(
    _In_ wchar_t Unit)
{
    if (Unit < 0x80)
        return (Unit >= L'a' && Unit <= L'z') || (Unit >= L'A' && Unit <= L'Z') || Unit == L'_';
    return (Unit >= 0xC0 && Unit <= 0xD6) || (Unit >= 0xD8 && Unit <= 0xF6) || (Unit >= 0xF8 && Unit <= 0x2FF) ||
           (Unit >= 0x370 && Unit <= 0x37D) || (Unit >= 0x37F && Unit <= 0x1FFF) || (Unit >= 0x200C && Unit <= 0x200D) ||
           (Unit >= 0x2070 && Unit <= 0x218F) || (Unit >= 0x2C00 && Unit <= 0x2FEF) || (Unit >= 0x3001 && Unit <= 0xDBFF) ||
           (Unit >= 0xF900 && Unit <= 0xFDCF) || (Unit >= 0xFDF0 && Unit <= 0xFFFD);
}

bool
XmlIsNameChar(
    _In_ wchar_t Unit)
{
    if (XmlIsNameStart(Unit))
        return true;
    return (Unit >= L'0' && Unit <= L'9') || Unit == L'-' || Unit == L'.' || Unit == 0xB7 || (Unit >= 0x300 && Unit <= 0x36F) ||
           (Unit >= 0x203F && Unit <= 0x2040) || (Unit >= 0xDC00 && Unit <= 0xDFFF);
}

bool
XmlIsSpace(
    _In_ wchar_t Unit)
{
    return Unit == L' ' || Unit == L'\t' || Unit == L'\n' || Unit == L'\r';
}

/*
 * Scans a qualified name, returning where it stops; a valid name is scanned to the end. Colon gets
 * the position of the prefix separator, 0 when there is none.
 */
size_t
XmlScanQName(
    _In_ std::wstring_view Text,
    _Out_ size_t *Colon)
{
    size_t Position = 0;
    size_t First = std::wstring_view::npos;

    *Colon = 0;
    if (Text.empty() || (!XmlIsNameStart(Text[0]) && Text[0] != L':'))
        return 0;

    for (;;)
    {
        if (Text[Position] == L':')
        {
            if (First != std::wstring_view::npos)
                break;
            First = Position;
        }
        Position++;
        if (Position >= Text.size() || (!XmlIsNameChar(Text[Position]) && Text[Position] != L':'))
            break;
    }

    if (First == std::wstring_view::npos)
        return Position;
    if (First == 0 || Position - First == 1)
        return First;
    *Colon = First;
    if (!XmlIsNameStart(Text[First + 1]))
        return First + 1;
    return Position;
}

bool
XmlIsQName(
    _In_ std::wstring_view Text)
{
    size_t Colon;

    return !Text.empty() && XmlScanQName(Text, &Colon) == Text.size();
}

bool
XmlIsNcName(
    _In_ std::wstring_view Text)
{
    if (Text.empty() || !XmlIsNameStart(Text[0]))
        return false;
    for (wchar_t Unit : Text)
    {
        if (!XmlIsNameChar(Unit))
            return false;
    }
    return true;
}

HRESULT
XmlCheckName(
    _In_ std::wstring_view Text)
{
    if (Text.empty())
        return E_INVALIDARG;
    return XmlIsQName(Text) ? S_OK : XmlBadName;
}

/* Control characters other than tab and line breaks, U+FFFE, U+FFFF and unpaired leading surrogates are refused */
bool
XmlTextIsValid(
    _In_ std::wstring_view Text)
{
    for (size_t Index = 0; Index < Text.size(); Index++)
    {
        wchar_t Unit = Text[Index];

        if ((Unit < 0x20 && Unit != L'\t' && Unit != L'\n' && Unit != L'\r') || Unit == 0xFFFE || Unit == 0xFFFF)
            return false;
        if (Unit >= 0xD800 && Unit <= 0xDBFF)
        {
            Index++;
            if (Index >= Text.size() || Text[Index] < 0xDC00 || Text[Index] > 0xDFFF)
                return false;
        }
    }
    return true;
}

/* Line breaks are kept as a single line feed, as the parser stores them */
std::wstring
XmlFoldBreaks(
    _In_ std::wstring_view Text)
{
    std::wstring Result;

    Result.reserve(Text.size());
    for (size_t Index = 0; Index < Text.size(); Index++)
    {
        if (Text[Index] == L'\r')
        {
            Result += L'\n';
            if (Index + 1 < Text.size() && Text[Index + 1] == L'\n')
                Index++;
        }
        else
        {
            Result += Text[Index];
        }
    }
    return Result;
}
