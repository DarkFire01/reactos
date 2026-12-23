/*
 * PROJECT:     ReactOS Xml Dom Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Markup written for GetXml and saved documents
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "xmldom.hpp"

namespace
{
    /* Prefix bindings in effect while writing, innermost last */
    struct XmlScope
    {
        std::wstring Prefix;
        std::wstring Uri;
    };

    class XmlWriter
    {
    public:
        explicit XmlWriter(
            _Inout_ std::wstring &Out) : m_Out(Out)
        {
        }

        void
        Write(
            _In_ const XNode *Node);

    private:
        void
        Text(
            _In_ std::wstring_view Text,
            _In_ bool Attribute);

        void
        Breaks(
            _In_ std::wstring_view Text);

        const std::wstring *
        Lookup(
            _In_ std::wstring_view Prefix) const;

        void
        Bind(
            _In_ std::wstring_view Prefix,
            _In_ std::wstring_view Uri,
            _In_ bool Declare);

        void
        Element(
            _In_ const XNode *Node);

        void
        Identifiers(
            _In_ const XDeclaration &Declaration);

        std::wstring &m_Out;
        std::vector<XmlScope> m_Scopes;
    };

    void
    XmlWriter::Breaks(
        _In_ std::wstring_view Text)
    {
        for (wchar_t Unit : Text)
        {
            if (Unit == L'\n')
                m_Out += L"\r\n";
            else
                m_Out += Unit;
        }
    }

    void
    XmlWriter::Text(
        _In_ std::wstring_view Text,
        _In_ bool Attribute)
    {
        for (wchar_t Unit : Text)
        {
            switch (Unit)
            {
            case L'&':
                m_Out += L"&amp;";
                break;
            case L'<':
                m_Out += L"&lt;";
                break;
            case L'>':
                if (Attribute)
                    m_Out += Unit;
                else
                    m_Out += L"&gt;";
                break;
            case L'"':
                if (Attribute)
                    m_Out += L"&quot;";
                else
                    m_Out += Unit;
                break;
            case L'\n':
                m_Out += L"\r\n";
                break;
            default:
                m_Out += Unit;
                break;
            }
        }
    }

    const std::wstring *
    XmlWriter::Lookup(
        _In_ std::wstring_view Prefix) const
    {
        for (size_t Index = m_Scopes.size(); Index > 0; Index--)
        {
            if (m_Scopes[Index - 1].Prefix == Prefix)
                return &m_Scopes[Index - 1].Uri;
        }
        return nullptr;
    }

    /* Records a binding and writes its declaration when the output does not have it yet */
    void
    XmlWriter::Bind(
        _In_ std::wstring_view Prefix,
        _In_ std::wstring_view Uri,
        _In_ bool Declare)
    {
        const std::wstring *Current = Lookup(Prefix);

        if (Prefix == L"xml" || Prefix == L"xmlns")
            return;
        if (Current ? *Current == Uri : Uri.empty())
            return;
        m_Scopes.push_back({ std::wstring(Prefix), std::wstring(Uri) });
        if (!Declare)
            return;
        m_Out += L" xmlns";
        if (!Prefix.empty())
        {
            m_Out += L':';
            m_Out += Prefix;
        }
        m_Out += L"=\"";
        Text(Uri, true);
        m_Out += L'"';
    }

    void
    XmlWriter::Element(
        _In_ const XNode *Node)
    {
        const size_t Depth = m_Scopes.size();

        m_Out += L'<';
        m_Out += Node->Name;

        /* Declarations written as attributes come first, then whatever the names still need */
        for (const XNode *Attribute : Node->Attributes)
        {
            if (Attribute->Uri != XmlNamespaceXmlns)
                continue;
            std::wstring_view Prefix = XNodePrefix(Attribute).empty() ? std::wstring_view() : XNodeLocalName(Attribute);
            m_Scopes.push_back({ std::wstring(Prefix), Attribute->Value });
        }
        if (!Node->Uri.empty() || !XNodePrefix(Node).empty())
            Bind(XNodePrefix(Node), Node->Uri, true);

        for (const XNode *Attribute : Node->Attributes)
        {
            m_Out += L' ';
            m_Out += Attribute->Name;
            m_Out += L"=\"";
            Text(Attribute->Value, true);
            m_Out += L'"';
        }
        for (const XNode *Attribute : Node->Attributes)
        {
            if (Attribute->Uri != XmlNamespaceXmlns && !Attribute->Uri.empty() && !XNodePrefix(Attribute).empty())
                Bind(XNodePrefix(Attribute), Attribute->Uri, true);
        }

        if (!Node->FirstChild && !Node->LongForm)
        {
            m_Out += L"/>";
        }
        else
        {
            m_Out += L'>';
            for (const XNode *Child = Node->FirstChild; Child; Child = Child->Next)
                Write(Child);
            m_Out += L"</";
            m_Out += Node->Name;
            m_Out += L'>';
        }
        m_Scopes.resize(Depth);
    }

    void
    XmlWriter::Identifiers(
        _In_ const XDeclaration &Declaration)
    {
        if (Declaration.HasPublic)
        {
            m_Out += L" PUBLIC \"";
            m_Out += Declaration.PublicId;
            m_Out += L'"';
            if (Declaration.HasSystem)
            {
                m_Out += L" \"";
                m_Out += Declaration.SystemId;
                m_Out += L'"';
            }
        }
        else if (Declaration.HasSystem)
        {
            m_Out += L" SYSTEM \"";
            m_Out += Declaration.SystemId;
            m_Out += L'"';
        }
    }

    void
    XmlWriter::Write(
        _In_ const XNode *Node)
    {
        switch (Node->Type)
        {
        case wdxd::NodeType_ElementNode:
            Element(Node);
            break;
        case wdxd::NodeType_AttributeNode:
            m_Out += Node->Name;
            m_Out += L"=\"";
            Text(Node->Value, true);
            m_Out += L'"';
            break;
        case wdxd::NodeType_TextNode:
            Text(Node->Value, false);
            break;
        case wdxd::NodeType_DataSectionNode:
            m_Out += L"<![CDATA[";
            Breaks(Node->Value);
            m_Out += L"]]>";
            break;
        case wdxd::NodeType_EntityReferenceNode:
            m_Out += L'&';
            m_Out += Node->Name;
            m_Out += L';';
            break;
        case wdxd::NodeType_ProcessingInstructionNode:
            m_Out += L"<?";
            m_Out += Node->Name;
            if (!Node->Value.empty())
            {
                m_Out += L' ';
                Breaks(Node->Value);
            }
            m_Out += L"?>";
            break;
        case wdxd::NodeType_CommentNode:
            m_Out += L"<!--";
            Breaks(Node->Value);
            m_Out += L"-->";
            break;
        case wdxd::NodeType_DocumentNode:
            for (const XNode *Child = Node->FirstChild; Child; Child = Child->Next)
            {
                Write(Child);
                if (!Node->Tree->KeepSpace)
                    m_Out += L"\r\n";
            }
            break;
        case wdxd::NodeType_DocumentFragmentNode:
            for (const XNode *Child = Node->FirstChild; Child; Child = Child->Next)
                Write(Child);
            break;
        case wdxd::NodeType_DocumentTypeNode:
            m_Out += L"<!DOCTYPE ";
            m_Out += Node->Name;
            if (Node->Declaration)
            {
                Identifiers(*Node->Declaration);
                if (Node->Declaration->HasSubset)
                {
                    m_Out += L" [";
                    Breaks(Node->Declaration->Subset);
                    m_Out += L']';
                }
            }
            m_Out += L'>';
            break;
        case wdxd::NodeType_EntityNode:
            m_Out += L"<!ENTITY ";
            m_Out += Node->Name;
            if (Node->Declaration && (Node->Declaration->HasPublic || Node->Declaration->HasSystem))
            {
                Identifiers(*Node->Declaration);
                if (Node->Declaration->HasNotation)
                {
                    m_Out += L" NDATA ";
                    m_Out += Node->Declaration->NotationName;
                }
            }
            else
            {
                m_Out += L" \"";
                Breaks(Node->Value);
                m_Out += L'"';
            }
            m_Out += L'>';
            break;
        case wdxd::NodeType_NotationNode:
            m_Out += L"<!NOTATION ";
            m_Out += Node->Name;
            if (Node->Declaration)
                Identifiers(*Node->Declaration);
            m_Out += L'>';
            break;
        default:
            break;
        }
    }
}

void
XmlWrite(
    _In_ const XNode *Node,
    _Inout_ std::wstring &Out)
{
    XmlWriter Writer(Out);

    Writer.Write(Node);
}
