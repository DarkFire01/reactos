/*
 * PROJECT:     ReactOS Xml Dom Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads XML text into a document tree
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "xmldom.hpp"

#include <map>

namespace
{
    /* Thrown inside the parser to unwind to the entry point with the error to report */
    struct XmlFault
    {
        HRESULT Code;
    };

    [[noreturn]] void
    XmlFail(
        _In_ HRESULT Code)
    {
        throw XmlFault{ Code };
    }

    struct XmlPrefixBinding
    {
        std::wstring Prefix;
        std::wstring Uri;
    };

    struct XmlOpenElement
    {
        XNode *Element;
        size_t Bindings;
        bool KeepSpace;
    };

    struct XmlPendingAttribute
    {
        std::wstring Name;
        std::wstring Value;
    };

    /* Expansions allowed per document before a reference loop is assumed */
    constexpr size_t XmlExpansionLimit = 100000;

    class XmlParser
    {
    public:
        XmlParser(
            _In_ XTree *Tree,
            _In_ const XmlParseOptions &Options) : m_Tree(Tree), m_Options(Options)
        {
        }

        void
        Document(
            _In_ std::wstring_view Text,
            _In_ XNode *Root);

        XNode *
        Declaration(
            _In_ std::wstring_view Data);

    private:
        bool AtEnd() const { return m_Position >= m_Text.size(); }

        wchar_t
        Peek(
            _In_ size_t Ahead = 0) const
        {
            return m_Position + Ahead < m_Text.size() ? m_Text[m_Position + Ahead] : L'\0';
        }

        bool
        LookingAt(
            _In_ std::wstring_view Literal) const
        {
            return m_Text.compare(m_Position, Literal.size(), Literal) == 0;
        }

        bool SkipSpaces();

        XNode *
        Create(
            _In_ wdxd::NodeType Type);

        void
        Append(
            _In_ XNode *Parent,
            _In_ XNode *Child);

        std::wstring
        ReadName(
            _In_ bool Qualified);

        std::wstring
        ReadLiteral(
            _In_ HRESULT Unclosed);

        void
        CheckCharacter(
            _In_ size_t Index) const;

        void
        ReadDeclaration(
            _In_ XNode *Root);

        std::wstring
        DeclarationBody(
            _In_ std::wstring Data,
            _Out_ bool *Ended);

        void
        ReadInstruction(
            _In_ XNode *Parent);

        void
        ReadComment(
            _In_ XNode *Parent);

        void
        ReadCData(
            _In_ XNode *Parent);

        void
        ReadDoctype(
            _In_ XNode *Root);

        void
        ReadSubset(
            _In_ XNode *Doctype);

        void
        ReadEntityDeclaration(
            _In_ XNode *Doctype);

        void
        ReadNotationDeclaration(
            _In_ XNode *Doctype);

        void
        SkipMarkupDeclaration();

        void
        ReadExternalId(
            _Inout_ XDeclaration &Declaration,
            _In_ bool PublicAlone);

        void
        ReadElement(
            _In_ XNode *Parent);

        bool
        ReadStartTag(
            _In_ XNode *Parent,
            _Out_ XNode **Element);

        void
        ReadEndTag();

        void
        ReadReference(
            _Inout_ std::wstring &Out,
            _In_ bool Attribute);

        void
        ExpandInValue(
            _In_ std::wstring_view Replacement,
            _Inout_ std::wstring &Out,
            _In_ size_t Depth);

        std::wstring ReadAttributeValue();

        void
        FlushText(
            _In_ XNode *Parent,
            _In_ bool KeepSpace);

        const std::wstring *
        Resolve(
            _In_ std::wstring_view Prefix) const;

        XTree *m_Tree;
        const XmlParseOptions &m_Options;
        std::wstring m_Text;
        size_t m_Position = 0;
        std::wstring m_Pending;
        std::vector<XmlPrefixBinding> m_Bindings;
        std::vector<XmlOpenElement> m_Open;
        std::map<std::wstring, std::wstring, std::less<>> m_Entities;
        size_t m_Expansions = 0;
        bool m_HaveRoot = false;
        bool m_HaveDoctype = false;
    };

    bool
    XmlParser::SkipSpaces()
    {
        const size_t Start = m_Position;

        while (!AtEnd() && XmlIsSpace(m_Text[m_Position]))
            m_Position++;
        return m_Position != Start;
    }

    XNode *
    XmlParser::Create(
        _In_ wdxd::NodeType Type)
    {
        XNode *Node = XNodeNew(m_Tree, Type);

        if (!Node)
            throw std::bad_alloc();
        return Node;
    }

    void
    XmlParser::Append(
        _In_ XNode *Parent,
        _In_ XNode *Child)
    {
        XNodeInsert(Parent, Child, nullptr);
    }

    /* Characters outside the XML character range are refused wherever text is read */
    void
    XmlParser::CheckCharacter(
        _In_ size_t Index) const
    {
        const wchar_t Unit = m_Text[Index];

        if (Unit < 0x20 && Unit != L'\t' && Unit != L'\n')
            XmlFail(XmlBadCharacter);
        if (Unit == 0xFFFE || Unit == 0xFFFF)
            XmlFail(XmlBadCharacter);
        if (Unit >= 0xD800 && Unit <= 0xDBFF && (Index + 1 >= m_Text.size() || m_Text[Index + 1] < 0xDC00 || m_Text[Index + 1] > 0xDFFF))
            XmlFail(XmlBadCharacter);
        if (Unit >= 0xDC00 && Unit <= 0xDFFF && (Index == 0 || m_Text[Index - 1] < 0xD800 || m_Text[Index - 1] > 0xDBFF))
            XmlFail(XmlBadCharacter);
    }

    std::wstring
    XmlParser::ReadName(
        _In_ bool Qualified)
    {
        const size_t Start = m_Position;
        size_t Colon;
        size_t Colons = 0;
        std::wstring_view Name;

        if (AtEnd())
            XmlFail(XmlUnexpectedEnd);
        if (!XmlIsNameStart(Peek()) && Peek() != L':')
            XmlFail(XmlBadNameStart);
        while (!AtEnd() && (XmlIsNameChar(Peek()) || Peek() == L':'))
        {
            if (Peek() == L':')
                Colons++;
            m_Position++;
        }

        Name = std::wstring_view(m_Text).substr(Start, m_Position - Start);
        if (Qualified)
        {
            if (Colons > 1)
                XmlFail(XmlManyColons);
            if (XmlScanQName(Name, &Colon) != Name.size())
                XmlFail(XmlBadNameChar);
        }
        return std::wstring(Name);
    }

    /* A quoted literal of a declaration, without reference processing */
    std::wstring
    XmlParser::ReadLiteral(
        _In_ HRESULT Unclosed)
    {
        wchar_t Quote = Peek();
        size_t Start;

        if (Quote != L'"' && Quote != L'\'')
            XmlFail(XmlMissingQuote);
        Start = ++m_Position;
        while (!AtEnd() && Peek() != Quote)
        {
            CheckCharacter(m_Position);
            m_Position++;
        }
        if (AtEnd())
            XmlFail(Unclosed);
        return m_Text.substr(Start, m_Position++ - Start);
    }

    /*
     * Pseudo attributes of an XML declaration, rewritten with double quotes. Version must come first,
     * then encoding and standalone, each at most once and in that order.
     */
    std::wstring
    XmlParser::DeclarationBody(
        _In_ std::wstring Data,
        _Out_ bool *Ended)
    {
        static const wchar_t *const Names[] = { L"version", L"encoding", L"standalone" };
        std::wstring Saved = std::move(m_Text);
        const size_t SavedPosition = m_Position;
        std::wstring Body;
        size_t Next = 0;

        m_Text = std::move(Data);
        m_Position = 0;
        for (;;)
        {
            bool Spaced = SkipSpaces();
            std::wstring Name;
            std::wstring Value;
            size_t Index;

            if (AtEnd() || LookingAt(L"?>"))
                break;
            if (!Spaced && Next != 0)
                XmlFail(XmlMissingSpace);
            Name = ReadName(false);
            for (Index = Next; Index < ARRAYSIZE(Names); Index++)
            {
                if (Name == Names[Index])
                    break;
            }
            if (Index == ARRAYSIZE(Names))
                XmlFail(XmlUnexpectedAttribute);
            if (Next == 0 && Index != 0)
                XmlFail(XmlVersionRequired);
            SkipSpaces();
            if (Peek() != L'=')
                XmlFail(XmlMissingEquals);
            m_Position++;
            SkipSpaces();
            Value = ReadLiteral(XmlUnclosedString);
            if (Index == 2 && Value != L"yes" && Value != L"no")
                XmlFail(XmlBadStandalone);
            if (Index == 0 && (Value.empty() || Value.find_first_not_of(L"0123456789.") != std::wstring::npos))
                XmlFail(XmlBadDeclaration);
            if (!Body.empty())
                Body += L' ';
            Body += Name;
            Body += L"=\"";
            Body += Value;
            Body += L'"';
            Next = Index + 1;
        }
        if (Next == 0)
            XmlFail(XmlBadDeclaration);

        *Ended = LookingAt(L"?>");
        const size_t Consumed = m_Position;
        m_Text = std::move(Saved);
        m_Position = SavedPosition + Consumed;
        return Body;
    }

    XNode *
    XmlParser::Declaration(
        _In_ std::wstring_view Data)
    {
        bool Ended;
        std::wstring Body = DeclarationBody(std::wstring(Data), &Ended);
        XNode *Node;

        if (Ended)
            XmlFail(XmlBadDeclaration);
        Node = Create(wdxd::NodeType_ProcessingInstructionNode);
        Node->Name = L"xml";
        Node->Value = std::move(Body);
        return Node;
    }

    void
    XmlParser::ReadDeclaration(
        _In_ XNode *Root)
    {
        bool Ended;
        std::wstring Body;
        XNode *Node;

        m_Position += 5;
        Body = DeclarationBody(m_Text.substr(m_Position), &Ended);
        if (!Ended)
            XmlFail(AtEnd() ? XmlUnexpectedEnd : XmlBadDeclaration);
        m_Position += 2;

        Node = Create(wdxd::NodeType_ProcessingInstructionNode);
        Node->Name = L"xml";
        Node->Value = std::move(Body);
        Append(Root, Node);
    }

    void
    XmlParser::ReadInstruction(
        _In_ XNode *Parent)
    {
        std::wstring Target;
        size_t Start;
        XNode *Node;

        m_Position += 2;
        Target = ReadName(false);
        if (_wcsicmp(Target.c_str(), L"xml") == 0)
            XmlFail(XmlBadXmlDeclaration);
        if (Target.find(L':') != std::wstring::npos)
            XmlFail(XmlBadNameChar);

        if (!LookingAt(L"?>") && !SkipSpaces())
            XmlFail(AtEnd() ? XmlUnclosedPi : XmlBadPiEnd);
        Start = m_Position;
        while (!AtEnd() && !LookingAt(L"?>"))
        {
            CheckCharacter(m_Position);
            m_Position++;
        }
        if (AtEnd())
            XmlFail(XmlUnclosedPi);

        Node = Create(wdxd::NodeType_ProcessingInstructionNode);
        Node->Name = std::move(Target);
        Node->Value = m_Text.substr(Start, m_Position - Start);
        m_Position += 2;
        Append(Parent, Node);
    }

    void
    XmlParser::ReadComment(
        _In_ XNode *Parent)
    {
        size_t Start;
        XNode *Node;

        m_Position += 4;
        Start = m_Position;
        for (;;)
        {
            if (AtEnd())
                XmlFail(XmlUnclosedComment);
            if (LookingAt(L"--"))
            {
                if (Peek(2) == L'>')
                    break;
                XmlFail(XmlBadComment);
            }
            CheckCharacter(m_Position);
            m_Position++;
        }

        Node = Create(wdxd::NodeType_CommentNode);
        Node->Value = m_Text.substr(Start, m_Position - Start);
        m_Position += 3;
        Append(Parent, Node);
    }

    void
    XmlParser::ReadCData(
        _In_ XNode *Parent)
    {
        size_t Start;
        XNode *Node;

        m_Position += 9;
        Start = m_Position;
        while (!LookingAt(L"]]>"))
        {
            if (AtEnd())
                XmlFail(XmlUnclosedCData);
            CheckCharacter(m_Position);
            m_Position++;
        }

        Node = Create(wdxd::NodeType_DataSectionNode);
        Node->Value = m_Text.substr(Start, m_Position - Start);
        m_Position += 3;
        Append(Parent, Node);
    }

    void
    XmlParser::ReadExternalId(
        _Inout_ XDeclaration &Declaration,
        _In_ bool PublicAlone)
    {
        if (LookingAt(L"SYSTEM"))
        {
            m_Position += 6;
            if (!SkipSpaces())
                XmlFail(XmlMissingSpace);
            Declaration.SystemId = ReadLiteral(XmlUnclosedString);
            Declaration.HasSystem = true;
        }
        else if (LookingAt(L"PUBLIC"))
        {
            m_Position += 6;
            if (!SkipSpaces())
                XmlFail(XmlMissingSpace);
            Declaration.PublicId = ReadLiteral(XmlUnclosedString);
            Declaration.HasPublic = true;
            const size_t Before = m_Position;
            const bool Spaced = SkipSpaces();
            if (Peek() == L'"' || Peek() == L'\'')
            {
                if (!Spaced)
                    XmlFail(XmlMissingSpace);
                Declaration.SystemId = ReadLiteral(XmlUnclosedString);
                Declaration.HasSystem = true;
            }
            else if (!PublicAlone)
            {
                XmlFail(XmlMissingQuote);
            }
            else
            {
                m_Position = Before;
            }
        }
    }

    /* Element and attribute list declarations are skipped, honoring quoted text */
    void
    XmlParser::SkipMarkupDeclaration()
    {
        while (!AtEnd() && Peek() != L'>')
        {
            if (Peek() == L'"' || Peek() == L'\'')
                ReadLiteral(XmlUnclosedDeclaration);
            else
                m_Position++;
        }
        if (AtEnd())
            XmlFail(XmlUnclosedDeclaration);
        m_Position++;
    }

    void
    XmlParser::ReadEntityDeclaration(
        _In_ XNode *Doctype)
    {
        bool Parameter = false;
        std::wstring Name;
        auto Declaration = std::make_unique<XDeclaration>();
        std::wstring Value;
        bool Internal = false;
        XNode *Node;

        m_Position += 8;
        if (!SkipSpaces())
            XmlFail(XmlMissingSpace);
        if (Peek() == L'%')
        {
            Parameter = true;
            m_Position++;
            if (!SkipSpaces())
                XmlFail(XmlMissingSpace);
        }
        Name = ReadName(false);
        if (!SkipSpaces())
            XmlFail(XmlMissingSpace);

        if (Peek() == L'"' || Peek() == L'\'')
        {
            std::wstring Literal = ReadLiteral(XmlUnclosedString);

            /* Character references are replaced now; entity references stay for when the entity is used */
            for (size_t Index = 0; Index < Literal.size(); Index++)
            {
                if (Literal[Index] == L'&' && Index + 1 < Literal.size() && Literal[Index + 1] == L'#')
                {
                    std::wstring Saved = std::move(m_Text);
                    const size_t SavedPosition = m_Position;
                    m_Text = Literal.substr(Index);
                    m_Position = 0;
                    ReadReference(Value, true);
                    Index += m_Position - 1;
                    m_Text = std::move(Saved);
                    m_Position = SavedPosition;
                }
                else
                {
                    Value += Literal[Index];
                }
            }
            Internal = true;
        }
        else
        {
            ReadExternalId(*Declaration, false);
            if (!Declaration->HasSystem && !Declaration->HasPublic)
                XmlFail(XmlBadDtdCharacter);
            const size_t Before = m_Position;
            if (SkipSpaces() && LookingAt(L"NDATA"))
            {
                m_Position += 5;
                if (!SkipSpaces())
                    XmlFail(XmlMissingSpace);
                Declaration->NotationName = ReadName(false);
                Declaration->HasNotation = true;
            }
            else
            {
                m_Position = Before;
            }
        }
        SkipSpaces();
        if (Peek() != L'>')
            XmlFail(AtEnd() ? XmlUnclosedDeclaration : XmlMissingGreater);
        m_Position++;

        if (Parameter)
            return;

        /* The first declaration of a name wins, and the predefined entities keep their meaning */
        if (m_Entities.find(Name) != m_Entities.end())
            return;
        if (Internal)
            m_Entities.emplace(Name, Value);
        else
            m_Entities.emplace(Name, std::wstring());

        Node = Create(wdxd::NodeType_EntityNode);
        Node->Name = std::move(Name);
        Node->Value = std::move(Value);
        Node->Declaration = std::move(Declaration);
        Node->ReadOnly = true;
        XNodeAddAttribute(Doctype, Node, Doctype->Attributes.size());
    }

    void
    XmlParser::ReadNotationDeclaration(
        _In_ XNode *Doctype)
    {
        auto Declaration = std::make_unique<XDeclaration>();
        std::wstring Name;
        XNode *Node;

        m_Position += 10;
        if (!SkipSpaces())
            XmlFail(XmlMissingSpace);
        Name = ReadName(false);
        if (!SkipSpaces())
            XmlFail(XmlMissingSpace);
        ReadExternalId(*Declaration, true);
        if (!Declaration->HasSystem && !Declaration->HasPublic)
            XmlFail(XmlBadDtdCharacter);
        SkipSpaces();
        if (Peek() != L'>')
            XmlFail(AtEnd() ? XmlUnclosedDeclaration : XmlMissingGreater);
        m_Position++;

        Node = Create(wdxd::NodeType_NotationNode);
        Node->Name = std::move(Name);
        Node->Declaration = std::move(Declaration);
        Node->ReadOnly = true;
        XNodeAddAttribute(Doctype, Node, Doctype->Notations.size());
    }

    void
    XmlParser::ReadSubset(
        _In_ XNode *Doctype)
    {
        for (;;)
        {
            SkipSpaces();
            if (AtEnd())
                XmlFail(XmlUnclosedDeclaration);
            if (Peek() == L']')
                return;
            if (LookingAt(L"<!ENTITY"))
            {
                ReadEntityDeclaration(Doctype);
            }
            else if (LookingAt(L"<!NOTATION"))
            {
                ReadNotationDeclaration(Doctype);
            }
            else if (LookingAt(L"<!ELEMENT") || LookingAt(L"<!ATTLIST"))
            {
                SkipMarkupDeclaration();
            }
            else if (LookingAt(L"<!--"))
            {
                m_Position += 4;
                while (!AtEnd() && !LookingAt(L"-->"))
                    m_Position++;
                if (AtEnd())
                    XmlFail(XmlUnclosedComment);
                m_Position += 3;
            }
            else if (LookingAt(L"<?"))
            {
                while (!AtEnd() && !LookingAt(L"?>"))
                    m_Position++;
                if (AtEnd())
                    XmlFail(XmlUnclosedPi);
                m_Position += 2;
            }
            else if (Peek() == L'%')
            {
                m_Position++;
                ReadName(false);
                if (Peek() != L';')
                    XmlFail(XmlMissingSemicolon);
                m_Position++;
            }
            else
            {
                XmlFail(XmlBadDtdCharacter);
            }
        }
    }

    void
    XmlParser::ReadDoctype(
        _In_ XNode *Root)
    {
        XNode *Doctype;

        if (m_HaveRoot)
            XmlFail(XmlLateDoctype);
        if (m_HaveDoctype)
            XmlFail(XmlManyDoctypes);
        if (m_Options.ProhibitDtd)
            XmlFail(XmlDtdProhibited);
        m_HaveDoctype = true;

        m_Position += 9;
        if (!SkipSpaces())
            XmlFail(XmlMissingSpace);
        Doctype = Create(wdxd::NodeType_DocumentTypeNode);
        Append(Root, Doctype);
        Doctype->Name = ReadName(true);
        Doctype->Declaration = std::make_unique<XDeclaration>();

        if (SkipSpaces())
            ReadExternalId(*Doctype->Declaration, false);
        SkipSpaces();
        if (Peek() == L'[')
        {
            const size_t Start = ++m_Position;

            ReadSubset(Doctype);
            Doctype->Declaration->Subset = m_Text.substr(Start, m_Position - Start);
            Doctype->Declaration->HasSubset = true;
            m_Position++;
            SkipSpaces();
        }
        if (Peek() != L'>')
            XmlFail(AtEnd() ? XmlUnclosedDeclaration : XmlMissingGreater);
        m_Position++;
    }

    const std::wstring *
    XmlParser::Resolve(
        _In_ std::wstring_view Prefix) const
    {
        for (size_t Index = m_Bindings.size(); Index > 0; Index--)
        {
            if (m_Bindings[Index - 1].Prefix == Prefix)
                return &m_Bindings[Index - 1].Uri;
        }
        return nullptr;
    }

    /* Replacement text of an entity used in an attribute value, expanded where it stands */
    void
    XmlParser::ExpandInValue(
        _In_ std::wstring_view Replacement,
        _Inout_ std::wstring &Out,
        _In_ size_t Depth)
    {
        if (Depth > 64 || ++m_Expansions > XmlExpansionLimit)
            XmlFail(static_cast<HRESULT>(0xC00CE003));

        for (size_t Index = 0; Index < Replacement.size(); Index++)
        {
            const wchar_t Unit = Replacement[Index];

            if (Unit == L'<')
                XmlFail(XmlLessThanInValue);
            if (Unit == L'&')
            {
                std::wstring Saved = std::move(m_Text);
                const size_t SavedPosition = m_Position;

                m_Text.assign(Replacement.substr(Index));
                m_Position = 0;
                ReadReference(Out, true);
                Index += m_Position - 1;
                m_Text = std::move(Saved);
                m_Position = SavedPosition;
            }
            else
            {
                Out += (Unit == L'\t' || Unit == L'\n') ? L' ' : Unit;
            }
        }
    }

    void
    XmlParser::ReadReference(
        _Inout_ std::wstring &Out,
        _In_ bool Attribute)
    {
        m_Position++;
        if (Peek() == L'#')
        {
            const bool Hex = Peek(1) == L'x';
            UINT32 Value = 0;
            bool Digits = false;

            m_Position += Hex ? 2 : 1;
            while (!AtEnd() && Peek() != L';')
            {
                const wchar_t Unit = Peek();
                UINT32 Digit;

                if (Unit >= L'0' && Unit <= L'9')
                    Digit = Unit - L'0';
                else if (Hex && Unit >= L'a' && Unit <= L'f')
                    Digit = Unit - L'a' + 10;
                else if (Hex && Unit >= L'A' && Unit <= L'F')
                    Digit = Unit - L'A' + 10;
                else
                    XmlFail(Hex ? XmlBadHex : XmlBadDecimal);
                Value = Value * (Hex ? 16 : 10) + Digit;
                if (Value > 0x10FFFF)
                    XmlFail(XmlBadUnicode);
                Digits = true;
                m_Position++;
            }
            if (AtEnd())
                XmlFail(XmlUnexpectedEnd);
            if (!Digits)
                XmlFail(Hex ? XmlBadHex : XmlBadDecimal);
            m_Position++;

            if ((Value < 0x20 && Value != 0x9 && Value != 0xA && Value != 0xD) || (Value >= 0xD800 && Value <= 0xDFFF) || Value == 0xFFFE ||
                Value == 0xFFFF)
            {
                XmlFail(XmlBadUnicode);
            }
            if (Value > 0xFFFF)
            {
                Value -= 0x10000;
                Out += static_cast<wchar_t>(0xD800 + (Value >> 10));
                Out += static_cast<wchar_t>(0xDC00 + (Value & 0x3FF));
            }
            else
            {
                Out += static_cast<wchar_t>(Value);
            }
            return;
        }

        if (AtEnd())
            XmlFail(XmlUnexpectedEnd);
        if (!XmlIsNameStart(Peek()))
            XmlFail(XmlBadReference);
        std::wstring Name = ReadName(false);
        if (AtEnd())
            XmlFail(XmlUnexpectedEnd);
        if (Peek() != L';')
            XmlFail(XmlMissingSemicolon);
        m_Position++;

        if (Name == L"lt")
            Out += L'<';
        else if (Name == L"gt")
            Out += L'>';
        else if (Name == L"amp")
            Out += L'&';
        else if (Name == L"apos")
            Out += L'\'';
        else if (Name == L"quot")
            Out += L'"';
        else
        {
            auto Found = m_Entities.find(Name);

            if (Found == m_Entities.end())
                XmlFail(XmlUndefinedEntity);
            if (Attribute)
            {
                ExpandInValue(Found->second, Out, 1);
            }
            else
            {
                /* Content of a general entity is read in place, as if it were written there */
                if (++m_Expansions > XmlExpansionLimit)
                    XmlFail(static_cast<HRESULT>(0xC00CE003));
                m_Text.insert(m_Position, Found->second);
            }
        }
    }

    std::wstring
    XmlParser::ReadAttributeValue()
    {
        const wchar_t Quote = Peek();
        std::wstring Value;

        if (Quote != L'"' && Quote != L'\'')
            XmlFail(AtEnd() ? XmlUnexpectedEnd : XmlMissingQuote);
        m_Position++;
        for (;;)
        {
            if (AtEnd())
                XmlFail(XmlUnclosedString);
            const wchar_t Unit = Peek();
            if (Unit == Quote)
                break;
            if (Unit == L'<')
                XmlFail(XmlLessThanInValue);
            if (Unit == L'&')
            {
                ReadReference(Value, true);
                continue;
            }
            CheckCharacter(m_Position);
            Value += (Unit == L'\t' || Unit == L'\n') ? L' ' : Unit;
            m_Position++;
        }
        m_Position++;
        return Value;
    }

    /* Reads a start tag; returns true when the element was written with an empty element tag */
    bool
    XmlParser::ReadStartTag(
        _In_ XNode *Parent,
        _Out_ XNode **Element)
    {
        std::vector<XmlPendingAttribute> Attributes;
        std::wstring Name;
        bool Empty = false;
        XNode *Node;

        m_Position++;
        Name = ReadName(true);
        for (;;)
        {
            const bool Spaced = SkipSpaces();

            if (AtEnd())
                XmlFail(XmlUnexpectedEnd);
            if (LookingAt(L"/>"))
            {
                m_Position += 2;
                Empty = true;
                break;
            }
            if (Peek() == L'>')
            {
                m_Position++;
                break;
            }
            if (!Spaced)
                XmlFail(XmlMissingSpace);

            XmlPendingAttribute Attribute;
            Attribute.Name = ReadName(true);
            SkipSpaces();
            if (Peek() != L'=')
                XmlFail(AtEnd() ? XmlUnexpectedEnd : XmlMissingEquals);
            m_Position++;
            SkipSpaces();
            Attribute.Value = ReadAttributeValue();
            for (const XmlPendingAttribute &Other : Attributes)
            {
                if (Other.Name == Attribute.Name)
                    XmlFail(XmlDuplicateAttribute);
            }
            Attributes.push_back(std::move(Attribute));
        }

        /* Namespace declarations of this element are in scope for its own name and attributes */
        for (const XmlPendingAttribute &Attribute : Attributes)
        {
            std::wstring_view AttributeName = Attribute.Name;

            if (AttributeName == L"xmlns")
            {
                if (Attribute.Value == XmlNamespaceXml || Attribute.Value == XmlNamespaceXmlns)
                    XmlFail(XmlReservedPrefix);
                m_Bindings.push_back({ std::wstring(), Attribute.Value });
            }
            else if (AttributeName.substr(0, 6) == L"xmlns:")
            {
                std::wstring_view Prefix = AttributeName.substr(6);

                if (Prefix == L"xmlns")
                    XmlFail(XmlReservedPrefix);
                if (Prefix == L"xml" ? Attribute.Value != XmlNamespaceXml : (Attribute.Value == XmlNamespaceXml || Attribute.Value == XmlNamespaceXmlns))
                    XmlFail(XmlReservedPrefix);
                if (Attribute.Value.empty())
                    XmlFail(XmlEmptyPrefixUri);
                m_Bindings.push_back({ std::wstring(Prefix), Attribute.Value });
            }
        }

        Node = Create(wdxd::NodeType_ElementNode);
        Append(Parent, Node);
        Node->Name = std::move(Name);
        Node->Namespaced = true;
        {
            std::wstring_view Prefix = XNodePrefix(Node);
            const std::wstring *Uri;

            if (Prefix == L"xml")
                Node->Uri = XmlNamespaceXml;
            else if (Prefix == L"xmlns")
                XmlFail(XmlReservedPrefix);
            else if ((Uri = Resolve(Prefix)) != nullptr)
                Node->Uri = *Uri;
            else if (!Prefix.empty())
                XmlFail(XmlUndeclaredPrefix);
        }

        for (XmlPendingAttribute &Pending : Attributes)
        {
            XNode *Attribute = Create(wdxd::NodeType_AttributeNode);
            std::wstring_view Prefix;

            Attribute->Name = std::move(Pending.Name);
            Attribute->Value = std::move(Pending.Value);
            Attribute->Namespaced = true;
            XNodeAddAttribute(Node, Attribute, Node->Attributes.size());

            Prefix = XNodePrefix(Attribute);
            if (Attribute->Name == L"xmlns" || Prefix == L"xmlns")
            {
                Attribute->Uri = XmlNamespaceXmlns;
            }
            else if (Prefix == L"xml")
            {
                Attribute->Uri = XmlNamespaceXml;
            }
            else if (!Prefix.empty())
            {
                const std::wstring *Uri = Resolve(Prefix);
                if (!Uri)
                    XmlFail(XmlUndeclaredPrefix);
                Attribute->Uri = *Uri;
            }
        }

        /* Two attributes may not share a namespace and local name even under different prefixes */
        for (size_t Index = 0; Index < Node->Attributes.size(); Index++)
        {
            for (size_t Other = Index + 1; Other < Node->Attributes.size(); Other++)
            {
                const XNode *Left = Node->Attributes[Index];
                const XNode *Right = Node->Attributes[Other];

                if (!Left->Uri.empty() && Left->Uri == Right->Uri && XNodeLocalName(Left) == XNodeLocalName(Right))
                    XmlFail(XmlDuplicateAttribute);
            }
        }

        *Element = Node;
        return Empty;
    }

    void
    XmlParser::ReadEndTag()
    {
        XmlOpenElement &Top = m_Open.back();
        std::wstring Name;

        m_Position += 2;
        Name = ReadName(true);
        if (Name != Top.Element->Name)
            XmlFail(XmlEndTagMismatch);
        SkipSpaces();
        if (AtEnd())
            XmlFail(XmlUnexpectedEnd);
        if (Peek() != L'>')
            XmlFail(XmlUnclosedEndTag);
        m_Position++;

        Top.Element->LongForm = true;
        m_Bindings.resize(Top.Bindings);
        m_Open.pop_back();
    }

    /* Whitespace only text is kept when the document or an xml:space scope asks for it */
    void
    XmlParser::FlushText(
        _In_ XNode *Parent,
        _In_ bool KeepSpace)
    {
        XNode *Node;

        if (m_Pending.empty())
            return;
        if (!KeepSpace && m_Pending.find_first_not_of(L" \t\n") == std::wstring::npos)
        {
            m_Pending.clear();
            return;
        }
        Node = Create(wdxd::NodeType_TextNode);
        Node->Value = std::move(m_Pending);
        m_Pending.clear();
        Append(Parent, Node);
    }

    void
    XmlParser::ReadElement(
        _In_ XNode *Parent)
    {
        XNode *Element;
        size_t Bindings = m_Bindings.size();
        bool KeepSpace = m_Options.KeepSpace;

        auto Open = [&](XNode *Container, bool Inherited) {
            bool Keep = Inherited;

            Bindings = m_Bindings.size();
            if (m_Options.MaxDepth && m_Open.size() + 1 > m_Options.MaxDepth)
                XmlFail(XmlTooDeep);
            if (ReadStartTag(Container, &Element))
            {
                m_Bindings.resize(Bindings);
                return;
            }
            if (XNode *Space = XNodeFindAttribute(Element, L"xml:space"))
            {
                if (Space->Value == L"preserve")
                    Keep = true;
                else if (Space->Value == L"default")
                    Keep = m_Options.KeepSpace;
            }
            m_Open.push_back({ Element, Bindings, Keep });
        };

        Open(Parent, KeepSpace);
        while (!m_Open.empty())
        {
            XmlOpenElement &Top = m_Open.back();
            XNode *Container = Top.Element;
            const bool Keep = Top.KeepSpace;

            if (AtEnd())
                XmlFail(XmlUnclosedTags);

            const wchar_t Unit = Peek();
            if (Unit == L'<')
            {
                FlushText(Container, Keep);
                if (Peek(1) == L'/')
                    ReadEndTag();
                else if (LookingAt(L"<!--"))
                    ReadComment(Container);
                else if (LookingAt(L"<![CDATA["))
                    ReadCData(Container);
                else if (Peek(1) == L'?')
                    ReadInstruction(Container);
                else if (Peek(1) == L'!')
                    XmlFail(XmlBadNameStart);
                else
                    Open(Container, Keep);
            }
            else if (Unit == L'&')
            {
                ReadReference(m_Pending, false);
            }
            else
            {
                if (Unit == L']' && LookingAt(L"]]>"))
                    XmlFail(XmlBadCDataEnd);
                CheckCharacter(m_Position);
                m_Pending += Unit;
                m_Position++;
            }
        }
    }

    void
    XmlParser::Document(
        _In_ std::wstring_view Text,
        _In_ XNode *Root)
    {
        if (!Text.empty() && Text[0] == 0xFEFF)
            Text.remove_prefix(1);
        m_Text = XmlFoldBreaks(Text);
        m_Position = 0;

        if (LookingAt(L"<?xml") && (XmlIsSpace(Peek(5)) || Peek(5) == L'?'))
            ReadDeclaration(Root);

        for (;;)
        {
            SkipSpaces();
            if (AtEnd())
                break;
            if (LookingAt(L"<?"))
            {
                ReadInstruction(Root);
            }
            else if (LookingAt(L"<!--"))
            {
                ReadComment(Root);
            }
            else if (LookingAt(L"<!DOCTYPE"))
            {
                ReadDoctype(Root);
            }
            else if (LookingAt(L"</"))
            {
                XmlFail(XmlUnexpectedEndTag);
            }
            else if (Peek() == L'<' && Peek(1) != L'!')
            {
                if (m_HaveRoot)
                    XmlFail(XmlManyRoots);
                m_HaveRoot = true;
                ReadElement(Root);
            }
            else
            {
                XmlFail(XmlBadTopLevel);
            }
        }
        if (!m_HaveRoot)
            XmlFail(XmlNoRoot);
    }
}

HRESULT
XmlParse(
    _In_ XTree *Tree,
    _In_ std::wstring_view Text,
    _In_ const XmlParseOptions &Options,
    _Outptr_ XNode **Content)
{
    XNode *Root = XNodeNew(Tree, wdxd::NodeType_DocumentNode);
    HRESULT Status = S_OK;

    *Content = nullptr;
    if (!Root)
        return E_OUTOFMEMORY;

    try
    {
        XmlParser Parser(Tree, Options);
        Parser.Document(Text, Root);
    }
    catch (const XmlFault &Fault)
    {
        Status = Fault.Code;
    }
    catch (const std::bad_alloc &)
    {
        Status = E_OUTOFMEMORY;
    }

    if (FAILED(Status))
    {
        XNodeFree(Root);
        return Status;
    }
    *Content = Root;
    return S_OK;
}

HRESULT
XmlParseDeclaration(
    _In_ XTree *Tree,
    _In_ std::wstring_view Data,
    _Outptr_ XNode **Node)
{
    XmlParseOptions Options;

    *Node = nullptr;
    try
    {
        XmlParser Parser(Tree, Options);
        *Node = Parser.Declaration(Data);
    }
    catch (const XmlFault &Fault)
    {
        return Fault.Code;
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

namespace
{
    struct XmlCodePage
    {
        const wchar_t *Name;
        UINT CodePage;
    };

    const XmlCodePage XmlCodePages[] = {
        { L"utf-8", CP_UTF8 },
        { L"us-ascii", 20127 },
        { L"ascii", 20127 },
        { L"iso-8859-1", 28591 },
        { L"latin1", 28591 },
        { L"iso-8859-2", 28592 },
        { L"iso-8859-5", 28595 },
        { L"iso-8859-7", 28597 },
        { L"iso-8859-9", 28599 },
        { L"iso-8859-15", 28605 },
        { L"windows-1250", 1250 },
        { L"windows-1251", 1251 },
        { L"windows-1252", 1252 },
        { L"windows-1253", 1253 },
        { L"windows-1254", 1254 },
        { L"windows-1255", 1255 },
        { L"windows-1256", 1256 },
        { L"windows-1257", 1257 },
        { L"windows-1258", 1258 },
        { L"shift_jis", 932 },
        { L"gb2312", 936 },
        { L"euc-kr", 51949 },
        { L"big5", 950 },
        { L"koi8-r", 20866 },
    };

    /* Encoding named by the declaration of a byte stream, read as ASCII */
    std::wstring
    XmlDeclaredEncoding(
        _In_reads_bytes_(Size) const BYTE *Bytes,
        _In_ size_t Size)
    {
        std::string Head(reinterpret_cast<const char *>(Bytes), Size < 512 ? Size : 512);
        size_t End;
        size_t Found;
        std::wstring Name;

        if (Head.compare(0, 5, "<?xml") != 0)
            return Name;
        End = Head.find("?>");
        Found = Head.find("encoding");
        if (End == std::string::npos || Found == std::string::npos || Found > End)
            return Name;
        Found = Head.find_first_of("\"'", Found);
        if (Found == std::string::npos || Found > End)
            return Name;
        const char Quote = Head[Found];
        const size_t Close = Head.find(Quote, Found + 1);
        if (Close == std::string::npos || Close > End)
            return Name;
        for (size_t Index = Found + 1; Index < Close; Index++)
            Name += static_cast<wchar_t>(Head[Index] >= 'A' && Head[Index] <= 'Z' ? Head[Index] + 32 : Head[Index]);
        return Name;
    }

    HRESULT
    XmlConvert(
        _In_ UINT CodePage,
        _In_reads_bytes_(Size) const BYTE *Bytes,
        _In_ size_t Size,
        _Out_ std::wstring &Text)
    {
        int Length;

        if (Size == 0)
            return S_OK;
        if (Size > INT_MAX)
            return E_OUTOFMEMORY;
        Length = MultiByteToWideChar(CodePage, 0, reinterpret_cast<const char *>(Bytes), static_cast<int>(Size), nullptr, 0);
        if (Length <= 0)
            return XmlBadCharacter;
        Text.resize(Length);
        MultiByteToWideChar(CodePage, 0, reinterpret_cast<const char *>(Bytes), static_cast<int>(Size), Text.data(), Length);
        return S_OK;
    }
}

/* Turns bytes of a file or buffer into text, from a byte order mark or the declared encoding */
HRESULT
XmlDecodeBytes(
    _In_reads_bytes_(Size) const BYTE *Bytes,
    _In_ size_t Size,
    _Out_ std::wstring &Text)
{
    return XmlTry([&]() -> HRESULT {
        bool Swap = false;
        bool Wide = false;

        Text.clear();
        if (Size >= 3 && Bytes[0] == 0xEF && Bytes[1] == 0xBB && Bytes[2] == 0xBF)
            return XmlConvert(CP_UTF8, Bytes + 3, Size - 3, Text);
        if (Size >= 2 && Bytes[0] == 0xFF && Bytes[1] == 0xFE)
        {
            Wide = true;
            Bytes += 2;
            Size -= 2;
        }
        else if (Size >= 2 && Bytes[0] == 0xFE && Bytes[1] == 0xFF)
        {
            Wide = Swap = true;
            Bytes += 2;
            Size -= 2;
        }
        else if (Size >= 2 && Bytes[0] == '<' && Bytes[1] == 0)
        {
            Wide = true;
        }
        else if (Size >= 2 && Bytes[0] == 0 && Bytes[1] == '<')
        {
            Wide = Swap = true;
        }

        if (Wide)
        {
            Text.resize(Size / 2);
            for (size_t Index = 0; Index < Text.size(); Index++)
            {
                const BYTE Low = Bytes[Index * 2 + (Swap ? 1 : 0)];
                const BYTE High = Bytes[Index * 2 + (Swap ? 0 : 1)];
                Text[Index] = static_cast<wchar_t>(Low | (High << 8));
            }
            return S_OK;
        }

        std::wstring Encoding = XmlDeclaredEncoding(Bytes, Size);
        if (Encoding.empty())
            return XmlConvert(CP_UTF8, Bytes, Size, Text);
        for (const XmlCodePage &Entry : XmlCodePages)
        {
            if (Encoding == Entry.Name)
                return XmlConvert(Entry.CodePage, Bytes, Size, Text);
        }
        return static_cast<HRESULT>(0xC00CE56E);
    });
}
