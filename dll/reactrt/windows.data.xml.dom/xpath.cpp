/*
 * PROJECT:     ReactOS Xml Dom Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     XPath 1.0 queries behind the node selector methods
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "xmldom.hpp"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <limits>

namespace
{
    /* Any failure to read or run a query is reported the same way */
    struct XPathFault
    {
    };

    [[noreturn]] void
    XPathFail()
    {
        throw XPathFault{};
    }

    enum class XToken
    {
        End,
        Number,
        Literal,
        NameTest,
        NodeType,
        Function,
        Axis,
        Operator,
        Slash,
        SlashSlash,
        Pipe,
        LeftParen,
        RightParen,
        LeftBracket,
        RightBracket,
        Comma,
        At,
        Dot,
        DotDot,
        ColonColon
    };

    struct XLexeme
    {
        XToken Kind = XToken::End;
        std::wstring Text;
        std::wstring Prefix;
        double Number = 0;
    };

    /* Splits a query into tokens, using the previous token to tell operators from names */
    std::vector<XLexeme>
    XPathTokenize(
        _In_ std::wstring_view Query)
    {
        std::vector<XLexeme> Tokens;
        size_t Position = 0;

        auto EndsOperand = [&]() {
            if (Tokens.empty())
                return false;
            switch (Tokens.back().Kind)
            {
            case XToken::Number:
            case XToken::Literal:
            case XToken::NameTest:
            case XToken::RightParen:
            case XToken::RightBracket:
            case XToken::Dot:
            case XToken::DotDot:
                return true;
            default:
                return false;
            }
        };

        auto ReadNcName = [&]() {
            const size_t Start = Position;

            if (Position >= Query.size() || !XmlIsNameStart(Query[Position]))
                XPathFail();
            while (Position < Query.size() && XmlIsNameChar(Query[Position]))
                Position++;
            return std::wstring(Query.substr(Start, Position - Start));
        };

        auto NextNonSpace = [&]() {
            size_t Index = Position;

            while (Index < Query.size() && XmlIsSpace(Query[Index]))
                Index++;
            return Index;
        };

        for (;;)
        {
            XLexeme Token;

            while (Position < Query.size() && XmlIsSpace(Query[Position]))
                Position++;
            if (Position >= Query.size())
                break;

            const wchar_t Unit = Query[Position];
            const wchar_t Following = Position + 1 < Query.size() ? Query[Position + 1] : L'\0';

            if (Unit == L'(' || Unit == L')' || Unit == L'[' || Unit == L']' || Unit == L',' || Unit == L'@' || Unit == L'|')
            {
                static const XToken Kinds[] = { XToken::LeftParen, XToken::RightParen, XToken::LeftBracket, XToken::RightBracket,
                                                XToken::Comma,     XToken::At,         XToken::Pipe };
                Token.Kind = Kinds[std::wstring_view(L"()[],@|").find(Unit)];
                Position++;
            }
            else if (Unit == L'/')
            {
                Token.Kind = (Following == L'/') ? XToken::SlashSlash : XToken::Slash;
                Position += (Following == L'/') ? 2 : 1;
            }
            else if (Unit == L':' && Following == L':')
            {
                Token.Kind = XToken::ColonColon;
                Position += 2;
            }
            else if (Unit == L'.' && Following == L'.')
            {
                Token.Kind = XToken::DotDot;
                Position += 2;
            }
            else if (Unit == L'.' && !(Following >= L'0' && Following <= L'9'))
            {
                Token.Kind = XToken::Dot;
                Position++;
            }
            else if ((Unit >= L'0' && Unit <= L'9') || Unit == L'.')
            {
                const size_t Start = Position;

                while (Position < Query.size() && Query[Position] >= L'0' && Query[Position] <= L'9')
                    Position++;
                if (Position < Query.size() && Query[Position] == L'.')
                {
                    Position++;
                    while (Position < Query.size() && Query[Position] >= L'0' && Query[Position] <= L'9')
                        Position++;
                }
                Token.Kind = XToken::Number;
                Token.Number = wcstod(std::wstring(Query.substr(Start, Position - Start)).c_str(), nullptr);
            }
            else if (Unit == L'"' || Unit == L'\'')
            {
                const size_t Close = Query.find(Unit, Position + 1);

                if (Close == std::wstring_view::npos)
                    XPathFail();
                Token.Kind = XToken::Literal;
                Token.Text = std::wstring(Query.substr(Position + 1, Close - Position - 1));
                Position = Close + 1;
            }
            else if (Unit == L'!' && Following == L'=')
            {
                Token.Kind = XToken::Operator;
                Token.Text = L"!=";
                Position += 2;
            }
            else if (Unit == L'<' || Unit == L'>')
            {
                Token.Kind = XToken::Operator;
                Token.Text = Unit;
                Position++;
                if (Following == L'=')
                {
                    Token.Text += L'=';
                    Position++;
                }
            }
            else if (Unit == L'=' || Unit == L'+' || Unit == L'-')
            {
                Token.Kind = XToken::Operator;
                Token.Text = Unit;
                Position++;
            }
            else if (Unit == L'*')
            {
                Position++;
                if (EndsOperand())
                {
                    Token.Kind = XToken::Operator;
                    Token.Text = L"*";
                }
                else
                {
                    Token.Kind = XToken::NameTest;
                    Token.Text = L"*";
                }
            }
            else if (XmlIsNameStart(Unit))
            {
                std::wstring Name = ReadNcName();

                if (EndsOperand())
                {
                    if (Name != L"and" && Name != L"or" && Name != L"mod" && Name != L"div")
                        XPathFail();
                    Token.Kind = XToken::Operator;
                    Token.Text = std::move(Name);
                }
                else
                {
                    if (Position + 1 < Query.size() && Query[Position] == L':' && Query[Position + 1] != L':')
                    {
                        Position++;
                        Token.Prefix = std::move(Name);
                        if (Query[Position] == L'*')
                        {
                            Position++;
                            Name = L"*";
                        }
                        else
                        {
                            Name = ReadNcName();
                        }
                    }

                    const size_t Next = NextNonSpace();
                    const bool Call = Next < Query.size() && Query[Next] == L'(';
                    const bool AxisName = Next + 1 < Query.size() && Query[Next] == L':' && Query[Next + 1] == L':';

                    Token.Text = std::move(Name);
                    if (AxisName && Token.Prefix.empty())
                        Token.Kind = XToken::Axis;
                    else if (Call && Token.Prefix.empty() &&
                             (Token.Text == L"node" || Token.Text == L"text" || Token.Text == L"comment" || Token.Text == L"processing-instruction"))
                        Token.Kind = XToken::NodeType;
                    else if (Call && Token.Text != L"*")
                        Token.Kind = XToken::Function;
                    else
                        Token.Kind = XToken::NameTest;
                }
            }
            else
            {
                /* Variables are never bound here, so a reference to one fails like any bad character */
                XPathFail();
            }
            Tokens.push_back(std::move(Token));
        }

        Tokens.push_back(XLexeme{});
        return Tokens;
    }

    enum class XAxis
    {
        Ancestor,
        AncestorOrSelf,
        Attribute,
        Child,
        Descendant,
        DescendantOrSelf,
        Following,
        FollowingSibling,
        Namespace,
        Parent,
        Preceding,
        PrecedingSibling,
        Self
    };

    enum class XTest
    {
        Name,
        Node,
        Text,
        Comment,
        Instruction
    };

    struct XExpr;
    using XExprRef = std::unique_ptr<XExpr>;

    struct XStep
    {
        XAxis Axis = XAxis::Child;
        XTest Test = XTest::Node;
        std::wstring Prefix;
        std::wstring Local;
        std::wstring Target;
        bool HasTarget = false;
        std::vector<XExprRef> Predicates;
    };

    enum class XKind
    {
        Binary,
        Negate,
        Union,
        Number,
        Literal,
        Function,
        Path
    };

    struct XExpr
    {
        XKind Kind;
        std::wstring Text;
        double Number = 0;
        std::vector<XExprRef> Operands;
        /* Path: an optional start expression with its own predicates, then steps */
        XExprRef Start;
        std::vector<XExprRef> Filters;
        bool Absolute = false;
        std::vector<XStep> Steps;
    };

    class XPathReader
    {
    public:
        explicit XPathReader(
            _In_ std::vector<XLexeme> Tokens) : m_Tokens(std::move(Tokens))
        {
        }

        XExprRef
        Read()
        {
            XExprRef Expression = Or();

            if (Current().Kind != XToken::End)
                XPathFail();
            return Expression;
        }

    private:
        const XLexeme &Current() const { return m_Tokens[m_Index]; }
        void Advance() { if (m_Index + 1 < m_Tokens.size()) m_Index++; }

        bool
        IsOperator(
            _In_ const wchar_t *Text) const
        {
            return Current().Kind == XToken::Operator && Current().Text == Text;
        }

        void
        Expect(
            _In_ XToken Kind)
        {
            if (Current().Kind != Kind)
                XPathFail();
            Advance();
        }

        static XExprRef
        Make(
            _In_ XKind Kind)
        {
            XExprRef Expression = std::make_unique<XExpr>();
            Expression->Kind = Kind;
            return Expression;
        }

        static XExprRef
        Binary(
            _In_ std::wstring Op,
            _In_ XExprRef Left,
            _In_ XExprRef Right)
        {
            XExprRef Expression = Make(XKind::Binary);

            Expression->Text = std::move(Op);
            Expression->Operands.push_back(std::move(Left));
            Expression->Operands.push_back(std::move(Right));
            return Expression;
        }

        template <class Next>
        XExprRef
        Chain(
            _In_ std::initializer_list<const wchar_t *> Ops,
            _In_ Next Operand)
        {
            XExprRef Left = (this->*Operand)();

            for (;;)
            {
                const wchar_t *Found = nullptr;

                for (const wchar_t *Op : Ops)
                {
                    if (IsOperator(Op))
                        Found = Op;
                }
                if (!Found)
                    return Left;
                Advance();
                Left = Binary(Found, std::move(Left), (this->*Operand)());
            }
        }

        XExprRef Or() { return Chain({ L"or" }, &XPathReader::And); }
        XExprRef And() { return Chain({ L"and" }, &XPathReader::Equality); }
        XExprRef Equality() { return Chain({ L"=", L"!=" }, &XPathReader::Relational); }
        XExprRef Relational() { return Chain({ L"<", L"<=", L">", L">=" }, &XPathReader::Additive); }
        XExprRef Additive() { return Chain({ L"+", L"-" }, &XPathReader::Multiplicative); }
        XExprRef Multiplicative() { return Chain({ L"*", L"div", L"mod" }, &XPathReader::Unary); }

        XExprRef
        Unary()
        {
            if (IsOperator(L"-"))
            {
                XExprRef Expression = Make(XKind::Negate);

                Advance();
                Expression->Operands.push_back(Unary());
                return Expression;
            }
            return Union();
        }

        XExprRef
        Union()
        {
            XExprRef Left = Path();

            while (Current().Kind == XToken::Pipe)
            {
                XExprRef Expression = Make(XKind::Union);

                Advance();
                Expression->Operands.push_back(std::move(Left));
                Expression->Operands.push_back(Path());
                Left = std::move(Expression);
            }
            return Left;
        }

        bool
        StartsStep() const
        {
            switch (Current().Kind)
            {
            case XToken::NameTest:
            case XToken::NodeType:
            case XToken::Axis:
            case XToken::At:
            case XToken::Dot:
            case XToken::DotDot:
                return true;
            default:
                return false;
            }
        }

        void
        DescendantStep(
            _Inout_ XExpr &Path)
        {
            XStep Step;

            Step.Axis = XAxis::DescendantOrSelf;
            Step.Test = XTest::Node;
            Path.Steps.push_back(std::move(Step));
        }

        void
        Relative(
            _Inout_ XExpr &Path)
        {
            Path.Steps.push_back(Step());
            for (;;)
            {
                if (Current().Kind == XToken::Slash)
                {
                    Advance();
                }
                else if (Current().Kind == XToken::SlashSlash)
                {
                    Advance();
                    DescendantStep(Path);
                }
                else
                {
                    return;
                }
                Path.Steps.push_back(Step());
            }
        }

        XExprRef
        Path()
        {
            XExprRef Expression = Make(XKind::Path);

            switch (Current().Kind)
            {
            case XToken::Slash:
                Advance();
                Expression->Absolute = true;
                if (StartsStep())
                    Relative(*Expression);
                return Expression;
            case XToken::SlashSlash:
                Advance();
                Expression->Absolute = true;
                DescendantStep(*Expression);
                Relative(*Expression);
                return Expression;
            case XToken::LeftParen:
            case XToken::Literal:
            case XToken::Number:
            case XToken::Function:
                break;
            default:
                Relative(*Expression);
                return Expression;
            }

            Expression->Start = Primary();
            while (Current().Kind == XToken::LeftBracket)
                Expression->Filters.push_back(Predicate());
            if (Current().Kind == XToken::Slash || Current().Kind == XToken::SlashSlash)
            {
                if (Current().Kind == XToken::SlashSlash)
                    DescendantStep(*Expression);
                Advance();
                Relative(*Expression);
            }
            else if (Expression->Filters.empty())
            {
                return std::move(Expression->Start);
            }
            return Expression;
        }

        XExprRef
        Primary()
        {
            XExprRef Expression;

            switch (Current().Kind)
            {
            case XToken::LeftParen:
                Advance();
                Expression = Or();
                Expect(XToken::RightParen);
                return Expression;
            case XToken::Literal:
                Expression = Make(XKind::Literal);
                Expression->Text = Current().Text;
                Advance();
                return Expression;
            case XToken::Number:
                Expression = Make(XKind::Number);
                Expression->Number = Current().Number;
                Advance();
                return Expression;
            default:
                break;
            }

            Expression = Make(XKind::Function);
            Expression->Text = Current().Text;
            if (!Current().Prefix.empty())
                XPathFail();
            Advance();
            Expect(XToken::LeftParen);
            if (Current().Kind != XToken::RightParen)
            {
                Expression->Operands.push_back(Or());
                while (Current().Kind == XToken::Comma)
                {
                    Advance();
                    Expression->Operands.push_back(Or());
                }
            }
            Expect(XToken::RightParen);
            return Expression;
        }

        XExprRef
        Predicate()
        {
            XExprRef Expression;

            Expect(XToken::LeftBracket);
            Expression = Or();
            Expect(XToken::RightBracket);
            return Expression;
        }

        XStep
        Step()
        {
            static const struct
            {
                const wchar_t *Name;
                XAxis Axis;
            } Axes[] = {
                { L"ancestor", XAxis::Ancestor },
                { L"ancestor-or-self", XAxis::AncestorOrSelf },
                { L"attribute", XAxis::Attribute },
                { L"child", XAxis::Child },
                { L"descendant", XAxis::Descendant },
                { L"descendant-or-self", XAxis::DescendantOrSelf },
                { L"following", XAxis::Following },
                { L"following-sibling", XAxis::FollowingSibling },
                { L"namespace", XAxis::Namespace },
                { L"parent", XAxis::Parent },
                { L"preceding", XAxis::Preceding },
                { L"preceding-sibling", XAxis::PrecedingSibling },
                { L"self", XAxis::Self },
            };
            XStep Step;

            if (Current().Kind == XToken::Dot || Current().Kind == XToken::DotDot)
            {
                Step.Axis = (Current().Kind == XToken::Dot) ? XAxis::Self : XAxis::Parent;
                Step.Test = XTest::Node;
                Advance();
                return Step;
            }

            if (Current().Kind == XToken::At)
            {
                Step.Axis = XAxis::Attribute;
                Advance();
            }
            else if (Current().Kind == XToken::Axis)
            {
                bool Known = false;

                for (const auto &Entry : Axes)
                {
                    if (Current().Text == Entry.Name)
                    {
                        Step.Axis = Entry.Axis;
                        Known = true;
                    }
                }
                if (!Known)
                    XPathFail();
                Advance();
                Expect(XToken::ColonColon);
            }

            if (Current().Kind == XToken::NameTest)
            {
                Step.Test = XTest::Name;
                Step.Prefix = Current().Prefix;
                Step.Local = Current().Text;
                Advance();
            }
            else if (Current().Kind == XToken::NodeType)
            {
                const std::wstring &Type = Current().Text;

                Step.Test = (Type == L"node") ? XTest::Node : (Type == L"text") ? XTest::Text : (Type == L"comment") ? XTest::Comment : XTest::Instruction;
                Advance();
                Expect(XToken::LeftParen);
                if (Step.Test == XTest::Instruction && Current().Kind == XToken::Literal)
                {
                    Step.Target = Current().Text;
                    Step.HasTarget = true;
                    Advance();
                }
                Expect(XToken::RightParen);
            }
            else
            {
                XPathFail();
            }

            while (Current().Kind == XToken::LeftBracket)
                Step.Predicates.push_back(Predicate());
            return Step;
        }

        std::vector<XLexeme> m_Tokens;
        size_t m_Index = 0;
    };

    struct XValue
    {
        enum class Type
        {
            Nodes,
            Number,
            String,
            Boolean
        } Kind = Type::Nodes;
        std::vector<XNode *> Nodes;
        double Number = 0;
        std::wstring String;
        bool Boolean = false;

        static XValue
        OfNumber(
            _In_ double Value)
        {
            XValue Result;
            Result.Kind = Type::Number;
            Result.Number = Value;
            return Result;
        }

        static XValue
        OfString(
            _In_ std::wstring Value)
        {
            XValue Result;
            Result.Kind = Type::String;
            Result.String = std::move(Value);
            return Result;
        }

        static XValue
        OfBoolean(
            _In_ bool Value)
        {
            XValue Result;
            Result.Kind = Type::Boolean;
            Result.Boolean = Value;
            return Result;
        }
    };

    struct XContext
    {
        XNode *Node;
        size_t Position;
        size_t Size;
    };

    bool
    XPathIsDeclaration(
        _In_ const XNode *Attribute)
    {
        return Attribute->Uri == XmlNamespaceXmlns || Attribute->Name == L"xmlns" || XNodePrefix(Attribute) == L"xmlns";
    }

    /* Nodes the data model sees as children; document type nodes have no place in it */
    bool
    XPathVisible(
        _In_ const XNode *Node)
    {
        return Node->Type != wdxd::NodeType_DocumentTypeNode;
    }

    XNode *
    XPathParent(
        _In_ const XNode *Node)
    {
        return XNodeUp(Node);
    }

    double
    XPathStringToNumber(
        _In_ std::wstring_view Text)
    {
        size_t Start = 0;
        size_t End = Text.size();
        size_t Index;
        bool Digits = false;

        while (Start < End && XmlIsSpace(Text[Start]))
            Start++;
        while (End > Start && XmlIsSpace(Text[End - 1]))
            End--;
        Index = Start;
        if (Index < End && Text[Index] == L'-')
            Index++;
        while (Index < End && Text[Index] >= L'0' && Text[Index] <= L'9')
        {
            Index++;
            Digits = true;
        }
        if (Index < End && Text[Index] == L'.')
        {
            Index++;
            while (Index < End && Text[Index] >= L'0' && Text[Index] <= L'9')
            {
                Index++;
                Digits = true;
            }
        }
        if (!Digits || Index != End)
            return std::numeric_limits<double>::quiet_NaN();
        return wcstod(std::wstring(Text.substr(Start, End - Start)).c_str(), nullptr);
    }

    /* Shortest form that reads back to the same value, spelled out without an exponent */
    std::wstring
    XPathNumberToString(
        _In_ double Value)
    {
        wchar_t Buffer[64];
        std::wstring Digits;
        std::wstring Result;
        int Exponent = 0;
        size_t Mark;
        bool Negative;

        if (std::isnan(Value))
            return L"NaN";
        if (std::isinf(Value))
            return Value > 0 ? L"Infinity" : L"-Infinity";
        if (Value == 0)
            return L"0";

        for (int Precision = 1; Precision <= 17; Precision++)
        {
            swprintf(Buffer, ARRAYSIZE(Buffer), L"%.*e", Precision - 1, Value);
            if (wcstod(Buffer, nullptr) == Value)
                break;
        }

        std::wstring_view Text = Buffer;
        Negative = Text[0] == L'-';
        if (Negative)
            Text.remove_prefix(1);
        Mark = Text.find(L'e');
        for (size_t Index = 0; Index < Mark; Index++)
        {
            if (Text[Index] != L'.')
                Digits += Text[Index];
        }
        Exponent = _wtoi(std::wstring(Text.substr(Mark + 1)).c_str());
        while (Digits.size() > 1 && Digits.back() == L'0')
            Digits.pop_back();

        if (Negative)
            Result += L'-';
        if (Exponent < 0)
        {
            Result += L"0.";
            Result.append(static_cast<size_t>(-Exponent - 1), L'0');
            Result += Digits;
        }
        else if (static_cast<size_t>(Exponent) + 1 >= Digits.size())
        {
            Result += Digits;
            Result.append(static_cast<size_t>(Exponent) + 1 - Digits.size(), L'0');
        }
        else
        {
            Result += Digits.substr(0, Exponent + 1);
            Result += L'.';
            Result += Digits.substr(Exponent + 1);
        }
        return Result;
    }


    struct XPrefix
    {
        std::wstring Prefix;
        std::wstring Uri;
    };

    class XPathRunner
    {
    public:
        XPathRunner(
            _In_ XNode *Context,
            _In_ std::wstring_view Namespaces)
        {
            ReadNamespaces(Namespaces);
            Number(XNodeTop(Context));
        }

        XValue
        Evaluate(
            _In_ const XExpr &Expression,
            _In_ const XContext &Context);

        static void
        Normalize(
            _Inout_ std::vector<XNode *> &Nodes);

    private:
        void
        ReadNamespaces(
            _In_ std::wstring_view Text);

        static void
        Number(
            _In_ XNode *Top);

        std::wstring
        Resolve(
            _In_ const std::wstring &Prefix) const;

        bool
        Matches(
            _In_ const XStep &Step,
            _In_ const XNode *Node) const;

        static void
        Subtree(
            _In_ XNode *Node,
            _In_ bool Self,
            _Inout_ std::vector<XNode *> &Out);

        static void
        Gather(
            _In_ XAxis Axis,
            _In_ XNode *Node,
            _Inout_ std::vector<XNode *> &Out);

        void
        ApplyStep(
            _In_ const XStep &Step,
            _In_ const std::vector<XNode *> &Input,
            _Out_ std::vector<XNode *> &Output);

        void
        Filter(
            _In_ const XExpr &Predicate,
            _Inout_ std::vector<XNode *> &Nodes);

        XValue
        Call(
            _In_ const XExpr &Expression,
            _In_ const XContext &Context);

        static std::wstring
        StringOf(
            _In_ const XNode *Node);

        static std::wstring
        ToString(
            _In_ const XValue &Value);

        static double
        ToNumber(
            _In_ const XValue &Value);

        static bool
        ToBoolean(
            _In_ const XValue &Value);

        static bool
        CompareAtoms(
            _In_ const std::wstring &Op,
            _In_ const XValue &Left,
            _In_ const XValue &Right);

        static bool
        Compare(
            _In_ const std::wstring &Op,
            _In_ const XValue &Left,
            _In_ const XValue &Right);

        std::vector<XPrefix> m_Prefixes;
    };

    /* Reads declarations written like xmlns:p='uri', separated by whitespace */
    void
    XPathRunner::ReadNamespaces(
        _In_ std::wstring_view Text)
    {
        size_t Position = 0;

        for (;;)
        {
            XPrefix Entry;
            size_t Start;

            while (Position < Text.size() && XmlIsSpace(Text[Position]))
                Position++;
            if (Position >= Text.size())
                return;
            if (Text.substr(Position, 5) != L"xmlns")
                XPathFail();
            Position += 5;
            if (Position < Text.size() && Text[Position] == L':')
            {
                Start = ++Position;
                while (Position < Text.size() && XmlIsNameChar(Text[Position]))
                    Position++;
                Entry.Prefix = std::wstring(Text.substr(Start, Position - Start));
                if (!XmlIsNcName(Entry.Prefix))
                    XPathFail();
            }
            while (Position < Text.size() && XmlIsSpace(Text[Position]))
                Position++;
            if (Position >= Text.size() || Text[Position] != L'=')
                XPathFail();
            Position++;
            while (Position < Text.size() && XmlIsSpace(Text[Position]))
                Position++;
            if (Position >= Text.size() || (Text[Position] != L'\'' && Text[Position] != L'"'))
                XPathFail();
            const size_t Close = Text.find(Text[Position], Position + 1);
            if (Close == std::wstring_view::npos)
                XPathFail();
            Entry.Uri = std::wstring(Text.substr(Position + 1, Close - Position - 1));
            Position = Close + 1;
            if (!Entry.Prefix.empty() && Entry.Uri.empty())
                XPathFail();
            m_Prefixes.push_back(std::move(Entry));
        }
    }

    /* Numbers every node reachable from Top in document order: a node, its attributes, then its children */
    void
    XPathRunner::Number(
        _In_ XNode *Top)
    {
        std::vector<XNode *> Pending;
        ULONG Counter = 0;

        Pending.push_back(Top);
        while (!Pending.empty())
        {
            XNode *Node = Pending.back();
            Pending.pop_back();

            Node->Order = Counter++;
            for (XNode *Attribute : Node->Attributes)
                Attribute->Order = Counter++;
            for (XNode *Notation : Node->Notations)
                Notation->Order = Counter++;
            for (XNode *Child = Node->LastChild; Child; Child = Child->Prev)
                Pending.push_back(Child);
        }
    }

    void
    XPathRunner::Normalize(
        _Inout_ std::vector<XNode *> &Nodes)
    {
        std::sort(Nodes.begin(), Nodes.end(), [](const XNode *Left, const XNode *Right) { return Left->Order < Right->Order; });
        Nodes.erase(std::unique(Nodes.begin(), Nodes.end()), Nodes.end());
    }

    std::wstring
    XPathRunner::Resolve(
        _In_ const std::wstring &Prefix) const
    {
        if (Prefix == L"xml")
            return std::wstring(XmlNamespaceXml);
        for (size_t Index = m_Prefixes.size(); Index > 0; Index--)
        {
            if (m_Prefixes[Index - 1].Prefix == Prefix)
                return m_Prefixes[Index - 1].Uri;
        }
        XPathFail();
    }

    bool
    XPathRunner::Matches(
        _In_ const XStep &Step,
        _In_ const XNode *Node) const
    {
        const wdxd::NodeType Principal = (Step.Axis == XAxis::Attribute) ? wdxd::NodeType_AttributeNode : wdxd::NodeType_ElementNode;

        switch (Step.Test)
        {
        case XTest::Node:
            return true;
        case XTest::Text:
            return Node->Type == wdxd::NodeType_TextNode || Node->Type == wdxd::NodeType_DataSectionNode;
        case XTest::Comment:
            return Node->Type == wdxd::NodeType_CommentNode;
        case XTest::Instruction:
            return Node->Type == wdxd::NodeType_ProcessingInstructionNode && (!Step.HasTarget || Node->Name == Step.Target);
        default:
            break;
        }

        if (Node->Type != Principal)
            return false;
        if (Step.Prefix.empty())
        {
            if (Step.Local == L"*")
                return true;
            return Node->Uri.empty() && XNodeLocalName(Node) == Step.Local;
        }
        if (Node->Uri != Resolve(Step.Prefix))
            return false;
        return Step.Local == L"*" || XNodeLocalName(Node) == Step.Local;
    }

    /* Descendants of Node in document order, attributes left out */
    void
    XPathRunner::Subtree(
        _In_ XNode *Node,
        _In_ bool Self,
        _Inout_ std::vector<XNode *> &Out)
    {
        std::vector<XNode *> Pending;

        if (Self)
            Out.push_back(Node);
        for (XNode *Child = Node->LastChild; Child; Child = Child->Prev)
            Pending.push_back(Child);
        while (!Pending.empty())
        {
            XNode *Current = Pending.back();
            Pending.pop_back();

            if (!XPathVisible(Current))
                continue;
            Out.push_back(Current);
            for (XNode *Child = Current->LastChild; Child; Child = Child->Prev)
                Pending.push_back(Child);
        }
    }

    /* Nodes along an axis in proximity order, so reverse axes come out nearest first */
    void
    XPathRunner::Gather(
        _In_ XAxis Axis,
        _In_ XNode *Node,
        _Inout_ std::vector<XNode *> &Out)
    {
        switch (Axis)
        {
        case XAxis::Self:
            Out.push_back(Node);
            break;
        case XAxis::Child:
            for (XNode *Child = Node->FirstChild; Child; Child = Child->Next)
            {
                if (XPathVisible(Child))
                    Out.push_back(Child);
            }
            break;
        case XAxis::Descendant:
        case XAxis::DescendantOrSelf:
            Subtree(Node, Axis == XAxis::DescendantOrSelf, Out);
            break;
        case XAxis::Parent:
            if (XNode *Up = XPathParent(Node))
                Out.push_back(Up);
            break;
        case XAxis::Ancestor:
        case XAxis::AncestorOrSelf:
            for (XNode *Up = (Axis == XAxis::AncestorOrSelf) ? Node : XPathParent(Node); Up; Up = XPathParent(Up))
                Out.push_back(Up);
            break;
        case XAxis::FollowingSibling:
            if (Node->Parent)
            {
                for (XNode *Sibling = Node->Next; Sibling; Sibling = Sibling->Next)
                {
                    if (XPathVisible(Sibling))
                        Out.push_back(Sibling);
                }
            }
            break;
        case XAxis::PrecedingSibling:
            if (Node->Parent)
            {
                for (XNode *Sibling = Node->Prev; Sibling; Sibling = Sibling->Prev)
                {
                    if (XPathVisible(Sibling))
                        Out.push_back(Sibling);
                }
            }
            break;
        case XAxis::Following:
        {
            XNode *Current = Node;

            if (!Node->Parent && Node->Owner)
            {
                Subtree(Node->Owner, false, Out);
                Current = Node->Owner;
            }
            for (; Current; Current = Current->Parent)
            {
                for (XNode *Sibling = Current->Next; Sibling; Sibling = Sibling->Next)
                {
                    if (XPathVisible(Sibling))
                        Subtree(Sibling, true, Out);
                }
            }
            break;
        }
        case XAxis::Preceding:
        {
            XNode *Current = (!Node->Parent && Node->Owner) ? Node->Owner : Node;

            for (; Current; Current = Current->Parent)
            {
                for (XNode *Sibling = Current->Prev; Sibling; Sibling = Sibling->Prev)
                {
                    std::vector<XNode *> Part;

                    if (!XPathVisible(Sibling))
                        continue;
                    Subtree(Sibling, true, Part);
                    Out.insert(Out.end(), Part.rbegin(), Part.rend());
                }
            }
            break;
        }
        case XAxis::Attribute:
            if (Node->Type == wdxd::NodeType_ElementNode)
            {
                for (XNode *Attribute : Node->Attributes)
                {
                    if (!XPathIsDeclaration(Attribute))
                        Out.push_back(Attribute);
                }
            }
            break;
        case XAxis::Namespace:
            break;
        }
    }

    void
    XPathRunner::ApplyStep(
        _In_ const XStep &Step,
        _In_ const std::vector<XNode *> &Input,
        _Out_ std::vector<XNode *> &Output)
    {
        Output.clear();
        for (XNode *Node : Input)
        {
            std::vector<XNode *> Axis;
            std::vector<XNode *> Selected;

            Gather(Step.Axis, Node, Axis);
            for (XNode *Candidate : Axis)
            {
                if (Matches(Step, Candidate))
                    Selected.push_back(Candidate);
            }
            for (const XExprRef &Predicate : Step.Predicates)
                Filter(*Predicate, Selected);
            Output.insert(Output.end(), Selected.begin(), Selected.end());
        }
        Normalize(Output);
    }

    void
    XPathRunner::Filter(
        _In_ const XExpr &Predicate,
        _Inout_ std::vector<XNode *> &Nodes)
    {
        std::vector<XNode *> Kept;

        for (size_t Index = 0; Index < Nodes.size(); Index++)
        {
            const XContext Context = { Nodes[Index], Index + 1, Nodes.size() };
            const XValue Value = Evaluate(Predicate, Context);
            bool Keep;

            if (Value.Kind == XValue::Type::Number)
                Keep = Value.Number == static_cast<double>(Index + 1);
            else
                Keep = ToBoolean(Value);
            if (Keep)
                Kept.push_back(Nodes[Index]);
        }
        Nodes = std::move(Kept);
    }

    std::wstring
    XPathRunner::StringOf(
        _In_ const XNode *Node)
    {
        std::wstring Text;

        XNodeGatherText(Node, Text);
        return Text;
    }

    std::wstring
    XPathRunner::ToString(
        _In_ const XValue &Value)
    {
        switch (Value.Kind)
        {
        case XValue::Type::Nodes:
            return Value.Nodes.empty() ? std::wstring() : StringOf(Value.Nodes.front());
        case XValue::Type::Number:
            return XPathNumberToString(Value.Number);
        case XValue::Type::String:
            return Value.String;
        default:
            return Value.Boolean ? L"true" : L"false";
        }
    }

    double
    XPathRunner::ToNumber(
        _In_ const XValue &Value)
    {
        switch (Value.Kind)
        {
        case XValue::Type::Number:
            return Value.Number;
        case XValue::Type::Boolean:
            return Value.Boolean ? 1.0 : 0.0;
        default:
            return XPathStringToNumber(ToString(Value));
        }
    }

    bool
    XPathRunner::ToBoolean(
        _In_ const XValue &Value)
    {
        switch (Value.Kind)
        {
        case XValue::Type::Nodes:
            return !Value.Nodes.empty();
        case XValue::Type::Number:
            return Value.Number != 0 && !std::isnan(Value.Number);
        case XValue::Type::String:
            return !Value.String.empty();
        default:
            return Value.Boolean;
        }
    }

    bool
    XPathRunner::CompareAtoms(
        _In_ const std::wstring &Op,
        _In_ const XValue &Left,
        _In_ const XValue &Right)
    {
        if (Op == L"=" || Op == L"!=")
        {
            bool Equal;

            if (Left.Kind == XValue::Type::Boolean || Right.Kind == XValue::Type::Boolean)
                Equal = ToBoolean(Left) == ToBoolean(Right);
            else if (Left.Kind == XValue::Type::Number || Right.Kind == XValue::Type::Number)
                Equal = ToNumber(Left) == ToNumber(Right);
            else
                Equal = ToString(Left) == ToString(Right);
            return (Op == L"=") ? Equal : !Equal;
        }

        const double A = ToNumber(Left);
        const double B = ToNumber(Right);

        if (Op == L"<")
            return A < B;
        if (Op == L"<=")
            return A <= B;
        if (Op == L">")
            return A > B;
        return A >= B;
    }

    bool
    XPathRunner::Compare(
        _In_ const std::wstring &Op,
        _In_ const XValue &Left,
        _In_ const XValue &Right)
    {
        const bool LeftNodes = Left.Kind == XValue::Type::Nodes;
        const bool RightNodes = Right.Kind == XValue::Type::Nodes;

        if (LeftNodes && RightNodes)
        {
            std::vector<XValue> Others;

            for (const XNode *Node : Right.Nodes)
                Others.push_back(XValue::OfString(StringOf(Node)));
            for (const XNode *Node : Left.Nodes)
            {
                const XValue Mine = XValue::OfString(StringOf(Node));

                for (const XValue &Other : Others)
                {
                    if (CompareAtoms(Op, Mine, Other))
                        return true;
                }
            }
            return false;
        }

        if (LeftNodes || RightNodes)
        {
            const XValue &Set = LeftNodes ? Left : Right;
            const XValue &Atom = LeftNodes ? Right : Left;

            if (Atom.Kind == XValue::Type::Boolean)
            {
                const XValue Truth = XValue::OfBoolean(ToBoolean(Set));
                return LeftNodes ? CompareAtoms(Op, Truth, Atom) : CompareAtoms(Op, Atom, Truth);
            }
            for (const XNode *Node : Set.Nodes)
            {
                const XValue Mine = XValue::OfString(StringOf(Node));

                if (LeftNodes ? CompareAtoms(Op, Mine, Atom) : CompareAtoms(Op, Atom, Mine))
                    return true;
            }
            return false;
        }

        return CompareAtoms(Op, Left, Right);
    }

    XValue
    XPathRunner::Evaluate(
        _In_ const XExpr &Expression,
        _In_ const XContext &Context)
    {
        switch (Expression.Kind)
        {
        case XKind::Number:
            return XValue::OfNumber(Expression.Number);
        case XKind::Literal:
            return XValue::OfString(Expression.Text);
        case XKind::Negate:
            return XValue::OfNumber(-ToNumber(Evaluate(*Expression.Operands[0], Context)));
        case XKind::Function:
            return Call(Expression, Context);
        case XKind::Union:
        {
            XValue Left = Evaluate(*Expression.Operands[0], Context);
            XValue Right = Evaluate(*Expression.Operands[1], Context);

            if (Left.Kind != XValue::Type::Nodes || Right.Kind != XValue::Type::Nodes)
                XPathFail();
            Left.Nodes.insert(Left.Nodes.end(), Right.Nodes.begin(), Right.Nodes.end());
            Normalize(Left.Nodes);
            return Left;
        }
        case XKind::Binary:
        {
            const std::wstring &Op = Expression.Text;

            if (Op == L"or")
                return XValue::OfBoolean(ToBoolean(Evaluate(*Expression.Operands[0], Context)) || ToBoolean(Evaluate(*Expression.Operands[1], Context)));
            if (Op == L"and")
                return XValue::OfBoolean(ToBoolean(Evaluate(*Expression.Operands[0], Context)) && ToBoolean(Evaluate(*Expression.Operands[1], Context)));

            const XValue Left = Evaluate(*Expression.Operands[0], Context);
            const XValue Right = Evaluate(*Expression.Operands[1], Context);

            if (Op == L"+")
                return XValue::OfNumber(ToNumber(Left) + ToNumber(Right));
            if (Op == L"-")
                return XValue::OfNumber(ToNumber(Left) - ToNumber(Right));
            if (Op == L"*")
                return XValue::OfNumber(ToNumber(Left) * ToNumber(Right));
            if (Op == L"div")
                return XValue::OfNumber(ToNumber(Left) / ToNumber(Right));
            if (Op == L"mod")
                return XValue::OfNumber(std::fmod(ToNumber(Left), ToNumber(Right)));
            return XValue::OfBoolean(Compare(Op, Left, Right));
        }
        default:
            break;
        }

        XValue Result;
        std::vector<XNode *> Next;

        if (Expression.Start)
        {
            XValue Start = Evaluate(*Expression.Start, Context);

            if (Start.Kind != XValue::Type::Nodes)
                XPathFail();
            Result.Nodes = std::move(Start.Nodes);
            Normalize(Result.Nodes);
            for (const XExprRef &Predicate : Expression.Filters)
                Filter(*Predicate, Result.Nodes);
        }
        else if (Expression.Absolute)
        {
            Result.Nodes.push_back(XNodeTop(Context.Node));
        }
        else
        {
            Result.Nodes.push_back(Context.Node);
        }

        for (const XStep &Step : Expression.Steps)
        {
            ApplyStep(Step, Result.Nodes, Next);
            Result.Nodes.swap(Next);
        }
        return Result;
    }

    double
    XPathRound(
        _In_ double Value)
    {
        if (std::isnan(Value) || std::isinf(Value))
            return Value;
        if (Value < 0 && Value >= -0.5)
            return -0.0;
        return std::floor(Value + 0.5);
    }

    XValue
    XPathRunner::Call(
        _In_ const XExpr &Expression,
        _In_ const XContext &Context)
    {
        const std::wstring &Name = Expression.Text;
        const size_t Count = Expression.Operands.size();
        std::vector<XValue> Args;

        auto Arity = [&](size_t Least, size_t Most) {
            if (Count < Least || Count > Most)
                XPathFail();
        };
        auto NodesArg = [&](size_t Index) -> const std::vector<XNode *> & {
            if (Args[Index].Kind != XValue::Type::Nodes)
                XPathFail();
            return Args[Index].Nodes;
        };
        auto StringArg = [&](size_t Index) {
            return (Index < Args.size()) ? ToString(Args[Index]) : StringOf(Context.Node);
        };

        for (const XExprRef &Operand : Expression.Operands)
            Args.push_back(Evaluate(*Operand, Context));

        if (Name == L"last")
        {
            Arity(0, 0);
            return XValue::OfNumber(static_cast<double>(Context.Size));
        }
        if (Name == L"position")
        {
            Arity(0, 0);
            return XValue::OfNumber(static_cast<double>(Context.Position));
        }
        if (Name == L"count")
        {
            Arity(1, 1);
            return XValue::OfNumber(static_cast<double>(NodesArg(0).size()));
        }
        if (Name == L"id")
        {
            /* Without DTD attribute types no attribute is an ID */
            Arity(1, 1);
            return XValue();
        }
        if (Name == L"local-name" || Name == L"namespace-uri" || Name == L"name")
        {
            const XNode *Node;

            Arity(0, 1);
            if (Count)
                Node = NodesArg(0).empty() ? nullptr : NodesArg(0).front();
            else
                Node = Context.Node;
            if (!Node)
                return XValue::OfString(std::wstring());

            const bool Named = Node->Type == wdxd::NodeType_ElementNode || Node->Type == wdxd::NodeType_AttributeNode;
            if (Name == L"namespace-uri")
                return XValue::OfString(Named ? Node->Uri : std::wstring());
            if (Node->Type == wdxd::NodeType_ProcessingInstructionNode)
                return XValue::OfString(Node->Name);
            if (!Named)
                return XValue::OfString(std::wstring());
            return XValue::OfString(Name == L"name" ? Node->Name : std::wstring(XNodeLocalName(Node)));
        }
        if (Name == L"string")
        {
            Arity(0, 1);
            return XValue::OfString(StringArg(0));
        }
        if (Name == L"concat")
        {
            std::wstring Text;

            if (Count < 2)
                XPathFail();
            for (const XValue &Arg : Args)
                Text += ToString(Arg);
            return XValue::OfString(std::move(Text));
        }
        if (Name == L"starts-with" || Name == L"contains" || Name == L"substring-before" || Name == L"substring-after")
        {
            Arity(2, 2);

            const std::wstring Text = ToString(Args[0]);
            const std::wstring Part = ToString(Args[1]);
            const size_t Found = Text.find(Part);

            if (Name == L"starts-with")
                return XValue::OfBoolean(Text.compare(0, Part.size(), Part) == 0);
            if (Name == L"contains")
                return XValue::OfBoolean(Found != std::wstring::npos);
            if (Found == std::wstring::npos)
                return XValue::OfString(std::wstring());
            if (Name == L"substring-before")
                return XValue::OfString(Text.substr(0, Found));
            return XValue::OfString(Text.substr(Found + Part.size()));
        }
        if (Name == L"substring")
        {
            Arity(2, 3);

            const std::wstring Text = ToString(Args[0]);
            const double Start = XPathRound(ToNumber(Args[1]));
            const double Length = (Count == 3) ? XPathRound(ToNumber(Args[2])) : 0;
            std::wstring Part;

            for (size_t Index = 0; Index < Text.size(); Index++)
            {
                const double Position = static_cast<double>(Index + 1);

                if (Position >= Start && (Count == 2 || Position < Start + Length))
                    Part += Text[Index];
            }
            return XValue::OfString(std::move(Part));
        }
        if (Name == L"string-length")
        {
            Arity(0, 1);
            return XValue::OfNumber(static_cast<double>(StringArg(0).size()));
        }
        if (Name == L"normalize-space")
        {
            std::wstring Text;
            bool Space = false;

            Arity(0, 1);
            for (wchar_t Unit : StringArg(0))
            {
                if (XmlIsSpace(Unit))
                {
                    Space = !Text.empty();
                    continue;
                }
                if (Space)
                    Text += L' ';
                Space = false;
                Text += Unit;
            }
            return XValue::OfString(std::move(Text));
        }
        if (Name == L"translate")
        {
            std::wstring Text;

            Arity(3, 3);

            const std::wstring From = ToString(Args[1]);
            const std::wstring To = ToString(Args[2]);
            for (wchar_t Unit : ToString(Args[0]))
            {
                const size_t Found = From.find(Unit);

                if (Found == std::wstring::npos)
                    Text += Unit;
                else if (Found < To.size())
                    Text += To[Found];
            }
            return XValue::OfString(std::move(Text));
        }
        if (Name == L"boolean")
        {
            Arity(1, 1);
            return XValue::OfBoolean(ToBoolean(Args[0]));
        }
        if (Name == L"not")
        {
            Arity(1, 1);
            return XValue::OfBoolean(!ToBoolean(Args[0]));
        }
        if (Name == L"true" || Name == L"false")
        {
            Arity(0, 0);
            return XValue::OfBoolean(Name == L"true");
        }
        if (Name == L"lang")
        {
            Arity(1, 1);

            const std::wstring Wanted = ToString(Args[0]);
            for (XNode *Node = Context.Node; Node; Node = XPathParent(Node))
            {
                const XNode *Attribute;

                if (Node->Type != wdxd::NodeType_ElementNode)
                    continue;
                Attribute = XNodeFindAttribute(Node, L"xml:lang");
                if (!Attribute)
                    continue;

                const std::wstring &Have = Attribute->Value;
                if (Have.size() < Wanted.size() || _wcsnicmp(Have.c_str(), Wanted.c_str(), Wanted.size()) != 0)
                    return XValue::OfBoolean(false);
                return XValue::OfBoolean(Have.size() == Wanted.size() || Have[Wanted.size()] == L'-');
            }
            return XValue::OfBoolean(false);
        }
        if (Name == L"number")
        {
            Arity(0, 1);
            if (Count)
                return XValue::OfNumber(ToNumber(Args[0]));
            return XValue::OfNumber(XPathStringToNumber(StringOf(Context.Node)));
        }
        if (Name == L"sum")
        {
            double Total = 0;

            Arity(1, 1);
            for (const XNode *Node : NodesArg(0))
                Total += XPathStringToNumber(StringOf(Node));
            return XValue::OfNumber(Total);
        }
        if (Name == L"floor" || Name == L"ceiling" || Name == L"round")
        {
            Arity(1, 1);

            const double Value = ToNumber(Args[0]);
            if (Name == L"floor")
                return XValue::OfNumber(std::floor(Value));
            if (Name == L"ceiling")
                return XValue::OfNumber(std::ceil(Value));
            return XValue::OfNumber(XPathRound(Value));
        }

        XPathFail();
    }
}

HRESULT
XPathSelect(
    _In_ XNode *Context,
    _In_ std::wstring_view Expression,
    _In_ std::wstring_view Namespaces,
    _In_ bool FirstOnly,
    _Out_ std::vector<XNode *> &Result)
{
    Result.clear();
    try
    {
        XPathReader Reader(XPathTokenize(Expression));
        XExprRef Query = Reader.Read();
        XPathRunner Runner(Context, Namespaces);
        XValue Value = Runner.Evaluate(*Query, XContext{ Context, 1, 1 });

        if (Value.Kind != XValue::Type::Nodes)
            return E_FAIL;
        XPathRunner::Normalize(Value.Nodes);
        Result = std::move(Value.Nodes);
        if (FirstOnly && Result.size() > 1)
            Result.resize(1);
    }
    catch (const XPathFault &)
    {
        return E_FAIL;
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}
