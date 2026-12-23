/*
 * PROJECT:     ReactOS Xml Dom Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared declarations of windows.data.xml.dom.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.storage.streams.h>
#include <windows.data.xml.dom.h>
#include <robuffer.h>

#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/async.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace ws = ABI::Windows::Storage;
namespace wss = ABI::Windows::Storage::Streams;
namespace wdxd = ABI::Windows::Data::Xml::Dom;

using XmlNodeIterator = wfc::IIterator<wdxd::IXmlNode *>;
using XmlNodeIterable = wfc::IIterable<wdxd::IXmlNode *>;
using XmlNodeVectorView = wfc::IVectorView<wdxd::IXmlNode *>;
using XmlLoadOperation = wf::IAsyncOperation<wdxd::XmlDocument *>;

namespace rt
{
    template <>
    struct InterfaceName<XmlNodeIterator>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Xml.Dom.IXmlNode>";
    };

    template <>
    struct InterfaceName<XmlLoadOperation>
    {
        static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Data.Xml.Dom.XmlDocument>";
    };
}

/* Errors the WinRT surface reports, in the facility msxml6 uses */
inline constexpr HRESULT XmlBadOffset = static_cast<HRESULT>(0xC00CF001);
inline constexpr HRESULT XmlBadHierarchy = static_cast<HRESULT>(0xC00CF003);
inline constexpr HRESULT XmlWrongDocument = static_cast<HRESULT>(0xC00CF004);
inline constexpr HRESULT XmlBadName = static_cast<HRESULT>(0xC00CF005);
inline constexpr HRESULT XmlNodeReadOnly = static_cast<HRESULT>(0xC00CF007);
inline constexpr HRESULT XmlNotFound = static_cast<HRESULT>(0xC00CF008);
inline constexpr HRESULT XmlBadNodeType = static_cast<HRESULT>(0xC00CF009);
inline constexpr HRESULT XmlAttributeOwned = static_cast<HRESULT>(0xC00CF00A);
inline constexpr HRESULT XmlBadNamespace = static_cast<HRESULT>(0xC00CF00E);
inline constexpr HRESULT XmlDocumentNotMovable = static_cast<HRESULT>(0xC00CE212);

/* Parser errors */
inline constexpr HRESULT XmlUndefinedEntity = static_cast<HRESULT>(0xC00CE002);
inline constexpr HRESULT XmlUndeclaredPrefix = static_cast<HRESULT>(0xC00CE01D);
inline constexpr HRESULT XmlEmptyPrefixUri = static_cast<HRESULT>(0xC00CE027);
inline constexpr HRESULT XmlMissingEquals = static_cast<HRESULT>(0xC00CE501);
inline constexpr HRESULT XmlMissingQuote = static_cast<HRESULT>(0xC00CE502);
inline constexpr HRESULT XmlBadComment = static_cast<HRESULT>(0xC00CE503);
inline constexpr HRESULT XmlBadNameStart = static_cast<HRESULT>(0xC00CE504);
inline constexpr HRESULT XmlBadNameChar = static_cast<HRESULT>(0xC00CE505);
inline constexpr HRESULT XmlLessThanInValue = static_cast<HRESULT>(0xC00CE506);
inline constexpr HRESULT XmlBadDeclaration = static_cast<HRESULT>(0xC00CE507);
inline constexpr HRESULT XmlBadCharacter = static_cast<HRESULT>(0xC00CE508);
inline constexpr HRESULT XmlMissingSpace = static_cast<HRESULT>(0xC00CE509);
inline constexpr HRESULT XmlMissingGreater = static_cast<HRESULT>(0xC00CE50A);
inline constexpr HRESULT XmlBadDtdCharacter = static_cast<HRESULT>(0xC00CE50C);
inline constexpr HRESULT XmlMissingSemicolon = static_cast<HRESULT>(0xC00CE50D);
inline constexpr HRESULT XmlBadReference = static_cast<HRESULT>(0xC00CE50E);
inline constexpr HRESULT XmlManyColons = static_cast<HRESULT>(0xC00CE51C);
inline constexpr HRESULT XmlBadDecimal = static_cast<HRESULT>(0xC00CE51D);
inline constexpr HRESULT XmlBadHex = static_cast<HRESULT>(0xC00CE51E);
inline constexpr HRESULT XmlBadUnicode = static_cast<HRESULT>(0xC00CE51F);
inline constexpr HRESULT XmlBadPiEnd = static_cast<HRESULT>(0xC00CE520);
inline constexpr HRESULT XmlUnexpectedEndTag = static_cast<HRESULT>(0xC00CE552);
inline constexpr HRESULT XmlUnclosedTags = static_cast<HRESULT>(0xC00CE553);
inline constexpr HRESULT XmlDuplicateAttribute = static_cast<HRESULT>(0xC00CE554);
inline constexpr HRESULT XmlManyRoots = static_cast<HRESULT>(0xC00CE555);
inline constexpr HRESULT XmlBadTopLevel = static_cast<HRESULT>(0xC00CE556);
inline constexpr HRESULT XmlBadXmlDeclaration = static_cast<HRESULT>(0xC00CE557);
inline constexpr HRESULT XmlNoRoot = static_cast<HRESULT>(0xC00CE558);
inline constexpr HRESULT XmlUnexpectedEnd = static_cast<HRESULT>(0xC00CE559);
inline constexpr HRESULT XmlBadCDataEnd = static_cast<HRESULT>(0xC00CE55C);
inline constexpr HRESULT XmlUnclosedPi = static_cast<HRESULT>(0xC00CE55D);
inline constexpr HRESULT XmlUnclosedEndTag = static_cast<HRESULT>(0xC00CE55F);
inline constexpr HRESULT XmlUnclosedString = static_cast<HRESULT>(0xC00CE560);
inline constexpr HRESULT XmlUnclosedComment = static_cast<HRESULT>(0xC00CE561);
inline constexpr HRESULT XmlUnclosedDeclaration = static_cast<HRESULT>(0xC00CE562);
inline constexpr HRESULT XmlUnclosedCData = static_cast<HRESULT>(0xC00CE564);
inline constexpr HRESULT XmlReservedPrefix = static_cast<HRESULT>(0xC00CE568);
inline constexpr HRESULT XmlVersionRequired = static_cast<HRESULT>(0xC00CE569);
inline constexpr HRESULT XmlUnexpectedAttribute = static_cast<HRESULT>(0xC00CE56C);
inline constexpr HRESULT XmlEndTagMismatch = static_cast<HRESULT>(0xC00CE56D);
inline constexpr HRESULT XmlBadStandalone = static_cast<HRESULT>(0xC00CE579);
inline constexpr HRESULT XmlLateDoctype = static_cast<HRESULT>(0xC00CE57E);
inline constexpr HRESULT XmlManyDoctypes = static_cast<HRESULT>(0xC00CE581);
inline constexpr HRESULT XmlDtdProhibited = static_cast<HRESULT>(0xC00CE584);
inline constexpr HRESULT XmlTooDeep = static_cast<HRESULT>(0xC00CE5FF);

/* Namespaces bound to the reserved prefixes */
inline constexpr std::wstring_view XmlNamespaceXml = L"http://www.w3.org/XML/1998/namespace";
inline constexpr std::wstring_view XmlNamespaceXmlns = L"http://www.w3.org/2000/xmlns/";

/* How a document is read; the defaults are those of a new XmlLoadSettings */
struct XmlParseOptions
{
    UINT32 MaxDepth = 256;
    bool ProhibitDtd = true;
    bool ResolveExternals = false;
    bool Validate = false;
    bool KeepSpace = true;
};

struct XTree;
class XmlNode;

/* Identifiers of a document type, entity or notation */
struct XDeclaration
{
    std::wstring PublicId;
    std::wstring SystemId;
    std::wstring NotationName;
    std::wstring Subset;
    bool HasPublic = false;
    bool HasSystem = false;
    bool HasNotation = false;
    bool HasSubset = false;
};

/*
 * A node of a document tree. Attributes hang off their element in Attributes, entities off their
 * document type, and both point back through Owner. Pins counts outside holders of this node,
 * SubtreePins those of everything below it, so a detached subtree nobody holds can be freed.
 */
struct XNode
{
    wdxd::NodeType Type = wdxd::NodeType_Invalid;
    XTree *Tree = nullptr;
    std::wstring Name;
    std::wstring Uri;
    std::wstring Value;
    XNode *Parent = nullptr;
    XNode *FirstChild = nullptr;
    XNode *LastChild = nullptr;
    XNode *Prev = nullptr;
    XNode *Next = nullptr;
    XNode *Owner = nullptr;
    std::vector<XNode *> Attributes;
    std::vector<XNode *> Notations;
    std::unique_ptr<XDeclaration> Declaration;
    XmlNode *Wrapper = nullptr;
    ULONG Pins = 0;
    ULONG SubtreePins = 0;
    ULONG Order = 0;
    /* Created with namespace awareness, so LocalName reports a value */
    bool Namespaced = false;
    /* An element read as a start and end tag pair keeps that form when written */
    bool LongForm = false;
    bool ReadOnly = false;
};

/* One document: its nodes, the lock every access takes and a change counter for iterators */
struct XTree : std::enable_shared_from_this<XTree>
{
    std::recursive_mutex Lock;
    XNode *Document = nullptr;
    ULONG Version = 0;
    bool KeepSpace = true;
    bool HasUri = false;
    std::wstring Uri;

    ~XTree();
};

using XTreeRef = std::shared_ptr<XTree>;
using XLock = std::lock_guard<std::recursive_mutex>;

/* Answered only by this module's nodes, so a node handed back can be told apart from a foreign one */
struct __declspec(uuid("5acb7cd0-ddae-4476-8425-bcb1be1e3740")) __declspec(novtable) IXmlNodeSource : IUnknown
{
    virtual XNode *STDMETHODCALLTYPE Source() = 0;
};

/* Runs a body that may throw std::bad_alloc, reporting it as running out of memory */
template <class F>
HRESULT
XmlTry(
    _In_ F &&Body) noexcept
{
    try
    {
        return Body();
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
    catch (...)
    {
        return E_UNEXPECTED;
    }
}

/* tree.cpp */
HRESULT
XTreeCreate(
    _Out_ XTreeRef *Tree);

XNode *
XNodeNew(
    _In_ XTree *Tree,
    _In_ wdxd::NodeType Type);

void
XNodeFree(
    _In_ XNode *Node);

XNode *
XNodeUp(
    _In_ const XNode *Node);

XNode *
XNodeTop(
    _In_ XNode *Node);

bool
XNodeContains(
    _In_ const XNode *Ancestor,
    _In_ const XNode *Node);

void
XNodePin(
    _In_ XNode *Node);

void
XNodeUnpin(
    _In_ XNode *Node);

void
XNodeReclaim(
    _In_ XNode *Node);

void
XNodeInsert(
    _In_ XNode *Parent,
    _In_ XNode *Child,
    _In_opt_ XNode *Before);

void
XNodeDetach(
    _In_ XNode *Node);

void
XNodeAddAttribute(
    _In_ XNode *Element,
    _In_ XNode *Attribute,
    _In_ size_t Index);

XNode *
XNodeFindAttribute(
    _In_ const XNode *Element,
    _In_ std::wstring_view Name);

XNode *
XNodeFindAttributeNS(
    _In_ const XNode *Element,
    _In_ std::wstring_view LocalName,
    _In_ std::wstring_view Uri);

XNode *
XNodeClone(
    _In_ const XNode *Source,
    _In_ XTree *Target,
    _In_ bool Deep);

void
XNodeClearChildren(
    _In_ XNode *Node);

std::wstring
XNodeName(
    _In_ const XNode *Node);

std::wstring_view
XNodePrefix(
    _In_ const XNode *Node);

std::wstring_view
XNodeLocalName(
    _In_ const XNode *Node);

bool
XNodeHasValue(
    _In_ const XNode *Node);

void
XNodeGatherText(
    _In_ const XNode *Node,
    _Inout_ std::wstring &Text);

bool
XNodeIsReadOnly(
    _In_ const XNode *Node);

bool
XmlIsNameStart(
    _In_ wchar_t Unit);

bool
XmlIsNameChar(
    _In_ wchar_t Unit);

bool
XmlIsSpace(
    _In_ wchar_t Unit);

size_t
XmlScanQName(
    _In_ std::wstring_view Text,
    _Out_ size_t *Colon);

bool
XmlIsQName(
    _In_ std::wstring_view Text);

bool
XmlIsNcName(
    _In_ std::wstring_view Text);

HRESULT
XmlCheckName(
    _In_ std::wstring_view Text);

bool
XmlTextIsValid(
    _In_ std::wstring_view Text);

std::wstring
XmlFoldBreaks(
    _In_ std::wstring_view Text);

/* parser.cpp */
HRESULT
XmlParse(
    _In_ XTree *Tree,
    _In_ std::wstring_view Text,
    _In_ const XmlParseOptions &Options,
    _Outptr_ XNode **Content);

HRESULT
XmlParseDeclaration(
    _In_ XTree *Tree,
    _In_ std::wstring_view Data,
    _Outptr_ XNode **Node);

HRESULT
XmlDecodeBytes(
    _In_reads_bytes_(Size) const BYTE *Bytes,
    _In_ size_t Size,
    _Out_ std::wstring &Text);

/* writer.cpp */
void
XmlWrite(
    _In_ const XNode *Node,
    _Inout_ std::wstring &Out);

/* xpath.cpp */
HRESULT
XPathSelect(
    _In_ XNode *Context,
    _In_ std::wstring_view Expression,
    _In_ std::wstring_view Namespaces,
    _In_ bool FirstOnly,
    _Out_ std::vector<XNode *> &Result);

/* node.cpp */
HRESULT
XmlWrap(
    _In_ XNode *Node,
    _In_ REFIID Iid,
    _Outptr_result_maybenull_ void **Out);

template <class I>
HRESULT
XmlWrapAs(
    _In_opt_ XNode *Node,
    _Outptr_result_maybenull_ I **Out)
{
    *Out = nullptr;
    if (!Node)
        return S_OK;
    return XmlWrap(Node, __uuidof(I), reinterpret_cast<void **>(Out));
}

XNode *
XmlSourceOf(
    _In_opt_ IUnknown *Object);

HRESULT
XmlBoxString(
    _In_ std::wstring_view Text,
    _Outptr_result_maybenull_ IInspectable **Value);

HRESULT
XmlUnboxString(
    _In_opt_ IInspectable *Value,
    _Out_ HSTRING *Text);

/* document.cpp */
HRESULT
XmlCreateDocument(
    _Outptr_ IInspectable **Document);

HRESULT
XmlCreateDocumentFactory(
    _Outptr_ IActivationFactory **Factory);

/* settings.cpp */
HRESULT
XmlCreateLoadSettingsFactory(
    _Outptr_ IActivationFactory **Factory);

HRESULT
XmlReadLoadSettings(
    _In_opt_ wdxd::IXmlLoadSettings *Settings,
    _In_ bool AllowExternals,
    _Out_ XmlParseOptions *Options);

/* lists.cpp */
enum class XListKind
{
    Children,
    Elements,
    Snapshot
};

HRESULT
XmlCreateNodeList(
    _In_ XNode *Root,
    _In_ XListKind Kind,
    _In_ std::wstring_view Name,
    _Outptr_ wdxd::IXmlNodeList **List);

HRESULT
XmlCreateSnapshot(
    _In_ XTree *Tree,
    _In_ const std::vector<XNode *> &Items,
    _Outptr_ wdxd::IXmlNodeList **List);

HRESULT
XmlCreateEmptyList(
    _Outptr_ wdxd::IXmlNodeList **List);

enum class XMapKind
{
    Attributes,
    Entities,
    Notations
};

HRESULT
XmlCreateNamedNodeMap(
    _In_ XNode *Owner,
    _In_ XMapKind Kind,
    _Outptr_ wdxd::IXmlNamedNodeMap **Map);

HRESULT
XmlCreateImplementation(
    _Outptr_ wdxd::IXmlDomImplementation **Implementation);

/* The runtime object of a node; one per node at a time so identity holds */
class XmlNode final
    : public rt::Object<XmlNode,
                        wdxd::IXmlNode,
                        wdxd::IXmlNodeSerializer,
                        wdxd::IXmlNodeSelector,
                        wdxd::IXmlElement,
                        wdxd::IXmlAttribute,
                        wdxd::IXmlCharacterData,
                        wdxd::IXmlText,
                        wdxd::IXmlCDataSection,
                        wdxd::IXmlComment,
                        wdxd::IXmlProcessingInstruction,
                        wdxd::IXmlDocumentFragment,
                        wdxd::IXmlDocumentType,
                        wdxd::IXmlEntityReference,
                        wdxd::IDtdEntity,
                        wdxd::IDtdNotation,
                        wdxd::IXmlDocument,
                        wdxd::IXmlDocumentIO,
                        wdxd::IXmlDocumentIO2,
                        rt::Cloaked<IXmlNodeSource>>
{
public:
    static constexpr bool WeakReferences = false;
    static const wchar_t *ClassName() { return L"Windows.Data.Xml.Dom.XmlElement"; }

    XmlNode(
        _In_ XTreeRef Tree,
        _In_ XNode *Node) noexcept;

    void FinalRelease();

    XNode *Node() const noexcept { return m_Node; }
    XTree *Tree() const noexcept { return m_Tree.get(); }

    STDMETHODIMP QueryInterface(REFIID Iid, void **Result) override;
    STDMETHODIMP GetIids(ULONG *Count, IID **Iids) override;
    STDMETHODIMP GetRuntimeClassName(HSTRING *ClassName) override;

    /* IXmlNodeSource */
    STDMETHODIMP_(XNode *) Source() override;

    /* IXmlNode */
    STDMETHODIMP get_NodeValue(IInspectable **Value) override;
    STDMETHODIMP put_NodeValue(IInspectable *Value) override;
    STDMETHODIMP get_NodeType(wdxd::NodeType *Value) override;
    STDMETHODIMP get_NodeName(HSTRING *Value) override;
    STDMETHODIMP get_ParentNode(wdxd::IXmlNode **Value) override;
    STDMETHODIMP get_ChildNodes(wdxd::IXmlNodeList **Value) override;
    STDMETHODIMP get_FirstChild(wdxd::IXmlNode **Value) override;
    STDMETHODIMP get_LastChild(wdxd::IXmlNode **Value) override;
    STDMETHODIMP get_PreviousSibling(wdxd::IXmlNode **Value) override;
    STDMETHODIMP get_NextSibling(wdxd::IXmlNode **Value) override;
    STDMETHODIMP get_Attributes(wdxd::IXmlNamedNodeMap **Value) override;
    STDMETHODIMP HasChildNodes(boolean *Value) override;
    STDMETHODIMP get_OwnerDocument(wdxd::IXmlDocument **Value) override;
    STDMETHODIMP InsertBefore(wdxd::IXmlNode *NewChild, wdxd::IXmlNode *ReferenceChild, wdxd::IXmlNode **Inserted) override;
    STDMETHODIMP ReplaceChild(wdxd::IXmlNode *NewChild, wdxd::IXmlNode *ReferenceChild, wdxd::IXmlNode **Previous) override;
    STDMETHODIMP RemoveChild(wdxd::IXmlNode *Child, wdxd::IXmlNode **Removed) override;
    STDMETHODIMP AppendChild(wdxd::IXmlNode *NewChild, wdxd::IXmlNode **Appended) override;
    STDMETHODIMP CloneNode(boolean Deep, wdxd::IXmlNode **Clone) override;
    STDMETHODIMP get_NamespaceUri(IInspectable **Value) override;
    STDMETHODIMP get_LocalName(IInspectable **Value) override;
    STDMETHODIMP get_Prefix(IInspectable **Value) override;
    STDMETHODIMP Normalize() override;
    STDMETHODIMP put_Prefix(IInspectable *Value) override;

    /* IXmlNodeSerializer */
    STDMETHODIMP GetXml(HSTRING *Xml) override;
    STDMETHODIMP get_InnerText(HSTRING *Value) override;
    STDMETHODIMP put_InnerText(HSTRING Value) override;

    /* IXmlNodeSelector */
    STDMETHODIMP SelectSingleNode(HSTRING XPath, wdxd::IXmlNode **Node) override;
    STDMETHODIMP SelectNodes(HSTRING XPath, wdxd::IXmlNodeList **Nodes) override;
    STDMETHODIMP SelectSingleNodeNS(HSTRING XPath, IInspectable *Namespaces, wdxd::IXmlNode **Node) override;
    STDMETHODIMP SelectNodesNS(HSTRING XPath, IInspectable *Namespaces, wdxd::IXmlNodeList **Nodes) override;

    /* IXmlElement */
    STDMETHODIMP get_TagName(HSTRING *Value) override;
    STDMETHODIMP GetAttribute(HSTRING Name, HSTRING *Value) override;
    STDMETHODIMP SetAttribute(HSTRING Name, HSTRING Value) override;
    STDMETHODIMP RemoveAttribute(HSTRING Name) override;
    STDMETHODIMP GetAttributeNode(HSTRING Name, wdxd::IXmlAttribute **Attribute) override;
    STDMETHODIMP SetAttributeNode(wdxd::IXmlAttribute *Attribute, wdxd::IXmlAttribute **Previous) override;
    STDMETHODIMP RemoveAttributeNode(wdxd::IXmlAttribute *Attribute, wdxd::IXmlAttribute **Removed) override;
    STDMETHODIMP GetElementsByTagName(HSTRING Name, wdxd::IXmlNodeList **Elements) override;
    STDMETHODIMP SetAttributeNS(IInspectable *NamespaceUri, HSTRING QualifiedName, HSTRING Value) override;
    STDMETHODIMP GetAttributeNS(IInspectable *NamespaceUri, HSTRING LocalName, HSTRING *Value) override;
    STDMETHODIMP RemoveAttributeNS(IInspectable *NamespaceUri, HSTRING LocalName) override;
    STDMETHODIMP SetAttributeNodeNS(wdxd::IXmlAttribute *Attribute, wdxd::IXmlAttribute **Previous) override;
    STDMETHODIMP GetAttributeNodeNS(IInspectable *NamespaceUri, HSTRING LocalName, wdxd::IXmlAttribute **Attribute) override;

    /* IXmlAttribute and IXmlDocumentType */
    STDMETHODIMP get_Name(HSTRING *Value) override;
    STDMETHODIMP get_Specified(boolean *Value) override;
    STDMETHODIMP get_Value(HSTRING *Value) override;
    STDMETHODIMP put_Value(HSTRING Value) override;

    /* IXmlCharacterData and IXmlProcessingInstruction */
    STDMETHODIMP get_Data(HSTRING *Value) override;
    STDMETHODIMP put_Data(HSTRING Value) override;
    STDMETHODIMP get_Length(UINT32 *Value) override;
    STDMETHODIMP SubstringData(UINT32 Offset, UINT32 Count, HSTRING *Data) override;
    STDMETHODIMP AppendData(HSTRING Data) override;
    STDMETHODIMP InsertData(UINT32 Offset, HSTRING Data) override;
    STDMETHODIMP DeleteData(UINT32 Offset, UINT32 Count) override;
    STDMETHODIMP ReplaceData(UINT32 Offset, UINT32 Count, HSTRING Data) override;

    /* IXmlText */
    STDMETHODIMP SplitText(UINT32 Offset, wdxd::IXmlText **Second) override;

    /* IXmlProcessingInstruction */
    STDMETHODIMP get_Target(HSTRING *Value) override;

    /* IXmlDocumentType */
    STDMETHODIMP get_Entities(wdxd::IXmlNamedNodeMap **Value) override;
    STDMETHODIMP get_Notations(wdxd::IXmlNamedNodeMap **Value) override;

    /* IDtdEntity and IDtdNotation */
    STDMETHODIMP get_PublicId(IInspectable **Value) override;
    STDMETHODIMP get_SystemId(IInspectable **Value) override;
    STDMETHODIMP get_NotationName(IInspectable **Value) override;

    /* IXmlDocument */
    STDMETHODIMP get_Doctype(wdxd::IXmlDocumentType **Value) override;
    STDMETHODIMP get_Implementation(wdxd::IXmlDomImplementation **Value) override;
    STDMETHODIMP get_DocumentElement(wdxd::IXmlElement **Value) override;
    STDMETHODIMP CreateElement(HSTRING TagName, wdxd::IXmlElement **Element) override;
    STDMETHODIMP CreateDocumentFragment(wdxd::IXmlDocumentFragment **Fragment) override;
    STDMETHODIMP CreateTextNode(HSTRING Data, wdxd::IXmlText **Text) override;
    STDMETHODIMP CreateComment(HSTRING Data, wdxd::IXmlComment **Comment) override;
    STDMETHODIMP CreateProcessingInstruction(HSTRING Target, HSTRING Data, wdxd::IXmlProcessingInstruction **Instruction) override;
    STDMETHODIMP CreateAttribute(HSTRING Name, wdxd::IXmlAttribute **Attribute) override;
    STDMETHODIMP CreateEntityReference(HSTRING Name, wdxd::IXmlEntityReference **Reference) override;
    STDMETHODIMP CreateCDataSection(HSTRING Data, wdxd::IXmlCDataSection **Section) override;
    STDMETHODIMP get_DocumentUri(HSTRING *Value) override;
    STDMETHODIMP CreateAttributeNS(IInspectable *NamespaceUri, HSTRING QualifiedName, wdxd::IXmlAttribute **Attribute) override;
    STDMETHODIMP CreateElementNS(IInspectable *NamespaceUri, HSTRING QualifiedName, wdxd::IXmlElement **Element) override;
    STDMETHODIMP GetElementById(HSTRING ElementId, wdxd::IXmlElement **Element) override;
    STDMETHODIMP ImportNode(wdxd::IXmlNode *Node, boolean Deep, wdxd::IXmlNode **Imported) override;

    /* IXmlDocumentIO */
    STDMETHODIMP LoadXml(HSTRING Xml) override;
    STDMETHODIMP LoadXmlWithSettings(HSTRING Xml, wdxd::IXmlLoadSettings *Settings) override;
    STDMETHODIMP SaveToFileAsync(ws::IStorageFile *File, wf::IAsyncAction **Operation) override;

    /* IXmlDocumentIO2 */
    STDMETHODIMP LoadXmlFromBuffer(wss::IBuffer *Buffer) override;
    STDMETHODIMP LoadXmlFromBufferWithSettings(wss::IBuffer *Buffer, wdxd::IXmlLoadSettings *Settings) override;

    /* Replaces the document's content with parsed text, leaving it empty on failure */
    HRESULT
    LoadText(
        _In_ std::wstring_view Text,
        _In_ const XmlParseOptions &Options);

    void
    SetDocumentUri(
        _In_ std::wstring_view Uri);

private:
    HRESULT
    MoveChild(
        _In_ wdxd::IXmlNode *NewChild,
        _In_opt_ wdxd::IXmlNode *ReferenceChild,
        _In_ bool Replace);

    HRESULT
    ChangeText(
        _In_ UINT32 Offset,
        _In_ UINT32 Count,
        _In_ std::wstring_view Insert);

    HRESULT
    PutText(
        _In_ std::wstring_view Text);

    HRESULT
    PlaceAttribute(
        _In_ wdxd::IXmlAttribute *Attribute,
        _In_ bool ByNamespace,
        _Out_ wdxd::IXmlAttribute **Previous);

    HRESULT
    Select(
        _In_ HSTRING XPath,
        _In_opt_ IInspectable *Namespaces,
        _In_ bool UseNamespaces,
        _In_ bool FirstOnly,
        _Out_ std::vector<XNode *> &Result);

    HRESULT
    CreateNamed(
        _In_ wdxd::NodeType Type,
        _In_opt_ IInspectable *NamespaceUri,
        _In_ HSTRING QualifiedName,
        _In_ bool Namespaced,
        _Out_ XNode **Created);

    XTreeRef m_Tree;
    XNode *m_Node;
};

HRESULT
XmlLoadFromStream(
    _In_ IStream *Stream,
    _In_ const XmlParseOptions &Options,
    _In_ XmlNode *Document);
