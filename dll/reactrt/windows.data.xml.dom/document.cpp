/*
 * PROJECT:     ReactOS Xml Dom Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     XmlDocument, its factory and document loading
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "xmldom.hpp"

extern "C"
HRESULT
WINAPI
CreateStreamOverRandomAccessStream(
    _In_ IUnknown *RandomAccessStream,
    _In_ REFIID Iid,
    _Outptr_ void **Stream);

/* IXmlDocument */

STDMETHODIMP
XmlNode::get_Doctype(
    wdxd::IXmlDocumentType **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    XLock Lock(m_Tree->Lock);
    for (XNode *Child = m_Node->FirstChild; Child; Child = Child->Next)
    {
        if (Child->Type == wdxd::NodeType_DocumentTypeNode)
            return XmlWrapAs(Child, Value);
    }
    return S_OK;
}

STDMETHODIMP
XmlNode::get_Implementation(
    wdxd::IXmlDomImplementation **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;
    return XmlCreateImplementation(Value);
}

STDMETHODIMP
XmlNode::get_DocumentElement(
    wdxd::IXmlElement **Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    XLock Lock(m_Tree->Lock);
    for (XNode *Child = m_Node->FirstChild; Child; Child = Child->Next)
    {
        if (Child->Type == wdxd::NodeType_ElementNode)
            return XmlWrapAs(Child, Value);
    }
    return S_OK;
}

namespace
{
    /* Wraps a node just made; a failure frees it since nothing else holds it yet */
    template <class I>
    HRESULT
    XmlHandOutNew(
        _In_ XNode *Node,
        _Outptr_ I **Out)
    {
        return XmlWrapAs(Node, Out);
    }

    HRESULT
    XmlNewData(
        _In_ XTree *Tree,
        _In_ wdxd::NodeType Type,
        _In_ std::wstring_view Data,
        _Out_ XNode **Created)
    {
        XNode *Node = XNodeNew(Tree, Type);
        HRESULT Status;

        *Created = nullptr;
        if (!Node)
            return E_OUTOFMEMORY;
        Status = XmlTry([&]() -> HRESULT {
            Node->Value = XmlFoldBreaks(Data);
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

    /* Comments and CDATA sections are made from the text up to an embedded null */
    std::wstring_view
    XmlUpToNull(
        _In_ HSTRING Text)
    {
        std::wstring_view View = rt::View(Text);
        const size_t End = View.find(L'\0');

        return (End == std::wstring_view::npos) ? View : View.substr(0, End);
    }
}

STDMETHODIMP
XmlNode::CreateElement(
    HSTRING TagName,
    wdxd::IXmlElement **Element)
{
    XNode *Node;
    HRESULT Status;

    if (!Element)
        return E_POINTER;
    *Element = nullptr;

    XLock Lock(m_Tree->Lock);
    Status = CreateNamed(wdxd::NodeType_ElementNode, nullptr, TagName, false, &Node);
    if (FAILED(Status))
        return Status;
    return XmlHandOutNew(Node, Element);
}

STDMETHODIMP
XmlNode::CreateDocumentFragment(
    wdxd::IXmlDocumentFragment **Fragment)
{
    XNode *Node;

    if (!Fragment)
        return E_POINTER;
    *Fragment = nullptr;

    XLock Lock(m_Tree->Lock);
    Node = XNodeNew(m_Tree.get(), wdxd::NodeType_DocumentFragmentNode);
    if (!Node)
        return E_OUTOFMEMORY;
    return XmlHandOutNew(Node, Fragment);
}

STDMETHODIMP
XmlNode::CreateTextNode(
    HSTRING Data,
    wdxd::IXmlText **Text)
{
    XNode *Node;
    HRESULT Status;

    if (!Text)
        return E_POINTER;
    *Text = nullptr;

    XLock Lock(m_Tree->Lock);
    Status = XmlNewData(m_Tree.get(), wdxd::NodeType_TextNode, rt::View(Data), &Node);
    if (FAILED(Status))
        return Status;
    return XmlHandOutNew(Node, Text);
}

STDMETHODIMP
XmlNode::CreateComment(
    HSTRING Data,
    wdxd::IXmlComment **Comment)
{
    XNode *Node;
    HRESULT Status;

    if (!Comment)
        return E_POINTER;
    *Comment = nullptr;

    XLock Lock(m_Tree->Lock);
    Status = XmlNewData(m_Tree.get(), wdxd::NodeType_CommentNode, XmlUpToNull(Data), &Node);
    if (FAILED(Status))
        return Status;
    return XmlHandOutNew(Node, Comment);
}

STDMETHODIMP
XmlNode::CreateCDataSection(
    HSTRING Data,
    wdxd::IXmlCDataSection **Section)
{
    XNode *Node;
    HRESULT Status;

    if (!Section)
        return E_POINTER;
    *Section = nullptr;

    XLock Lock(m_Tree->Lock);
    Status = XmlNewData(m_Tree.get(), wdxd::NodeType_DataSectionNode, XmlUpToNull(Data), &Node);
    if (FAILED(Status))
        return Status;
    return XmlHandOutNew(Node, Section);
}

/* A target reading "xml" up to any null makes an XML declaration whose data must parse as one */
STDMETHODIMP
XmlNode::CreateProcessingInstruction(
    HSTRING Target,
    HSTRING Data,
    wdxd::IXmlProcessingInstruction **Instruction)
{
    const std::wstring_view Name = rt::View(Target);
    XNode *Node;
    HRESULT Status;

    if (!Instruction)
        return E_POINTER;
    *Instruction = nullptr;

    XLock Lock(m_Tree->Lock);

    if (XmlUpToNull(Target) == L"xml")
    {
        Status = XmlParseDeclaration(m_Tree.get(), XmlUpToNull(Data), &Node);
        if (FAILED(Status))
            return Status;
        return XmlHandOutNew(Node, Instruction);
    }

    if (!XmlIsNcName(Name) || _wcsicmp(std::wstring(Name).c_str(), L"xml") == 0)
        return E_FAIL;
    Status = XmlNewData(m_Tree.get(), wdxd::NodeType_ProcessingInstructionNode, rt::View(Data), &Node);
    if (FAILED(Status))
        return Status;
    Status = XmlTry([&]() -> HRESULT {
        Node->Name = Name;
        return S_OK;
    });
    if (FAILED(Status))
    {
        XNodeFree(Node);
        return Status;
    }
    return XmlHandOutNew(Node, Instruction);
}

STDMETHODIMP
XmlNode::CreateAttribute(
    HSTRING Name,
    wdxd::IXmlAttribute **Attribute)
{
    XNode *Node;
    HRESULT Status;

    if (!Attribute)
        return E_POINTER;
    *Attribute = nullptr;

    XLock Lock(m_Tree->Lock);
    Status = CreateNamed(wdxd::NodeType_AttributeNode, nullptr, Name, false, &Node);
    if (FAILED(Status))
        return Status;
    return XmlHandOutNew(Node, Attribute);
}

STDMETHODIMP
XmlNode::CreateEntityReference(
    HSTRING Name,
    wdxd::IXmlEntityReference **Reference)
{
    XNode *Node;
    HRESULT Status;

    if (!Reference)
        return E_POINTER;
    *Reference = nullptr;

    XLock Lock(m_Tree->Lock);
    Status = CreateNamed(wdxd::NodeType_EntityReferenceNode, nullptr, Name, false, &Node);
    if (FAILED(Status))
        return Status;
    return XmlHandOutNew(Node, Reference);
}

STDMETHODIMP
XmlNode::get_DocumentUri(
    HSTRING *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    XLock Lock(m_Tree->Lock);
    if (!m_Tree->HasUri)
        return S_OK;
    return WindowsCreateString(m_Tree->Uri.data(), static_cast<UINT32>(m_Tree->Uri.size()), Value);
}

STDMETHODIMP
XmlNode::CreateAttributeNS(
    IInspectable *NamespaceUri,
    HSTRING QualifiedName,
    wdxd::IXmlAttribute **Attribute)
{
    XNode *Node;
    HRESULT Status;

    if (!Attribute)
        return E_POINTER;
    *Attribute = nullptr;

    XLock Lock(m_Tree->Lock);
    Status = CreateNamed(wdxd::NodeType_AttributeNode, NamespaceUri, QualifiedName, true, &Node);
    if (FAILED(Status))
        return Status;
    return XmlHandOutNew(Node, Attribute);
}

STDMETHODIMP
XmlNode::CreateElementNS(
    IInspectable *NamespaceUri,
    HSTRING QualifiedName,
    wdxd::IXmlElement **Element)
{
    XNode *Node;
    HRESULT Status;

    if (!Element)
        return E_POINTER;
    *Element = nullptr;

    XLock Lock(m_Tree->Lock);
    Status = CreateNamed(wdxd::NodeType_ElementNode, NamespaceUri, QualifiedName, true, &Node);
    if (FAILED(Status))
        return Status;
    return XmlHandOutNew(Node, Element);
}

/* Without DTD attribute types no attribute is an ID */
STDMETHODIMP
XmlNode::GetElementById(
    HSTRING ElementId,
    wdxd::IXmlElement **Element)
{
    UNREFERENCED_PARAMETER(ElementId);

    if (!Element)
        return E_POINTER;
    *Element = nullptr;
    return S_OK;
}

STDMETHODIMP
XmlNode::ImportNode(
    wdxd::IXmlNode *Node,
    boolean Deep,
    wdxd::IXmlNode **Imported)
{
    XNode *Source;
    XNode *Copy;

    if (!Imported)
        return E_POINTER;
    *Imported = nullptr;
    Source = XmlSourceOf(Node);
    if (!Source)
        return E_INVALIDARG;

    switch (Source->Type)
    {
    case wdxd::NodeType_DocumentNode:
    case wdxd::NodeType_DocumentTypeNode:
    case wdxd::NodeType_EntityNode:
    case wdxd::NodeType_NotationNode:
        return XmlBadNodeType;
    default:
        break;
    }

    if (Source->Tree == m_Tree.get())
    {
        XLock Lock(m_Tree->Lock);
        Copy = XNodeClone(Source, m_Tree.get(), Deep != FALSE);
    }
    else
    {
        std::scoped_lock Both(Source->Tree->Lock, m_Tree->Lock);
        Copy = XNodeClone(Source, m_Tree.get(), Deep != FALSE);
    }
    if (!Copy)
        return E_OUTOFMEMORY;

    XLock Lock(m_Tree->Lock);
    return XmlHandOutNew(Copy, Imported);
}

/* Document loading */

HRESULT
XmlNode::LoadText(
    _In_ std::wstring_view Text,
    _In_ const XmlParseOptions &Options)
{
    XLock Lock(m_Tree->Lock);
    XNode *Content;
    HRESULT Status;

    Status = XmlParse(m_Tree.get(), Text, Options, &Content);
    XNodeClearChildren(m_Node);
    m_Tree->KeepSpace = Options.KeepSpace;
    if (FAILED(Status))
        return Status;

    /* The parsed nodes are held by nobody yet, so they move over without pin bookkeeping */
    m_Node->FirstChild = Content->FirstChild;
    m_Node->LastChild = Content->LastChild;
    for (XNode *Child = m_Node->FirstChild; Child; Child = Child->Next)
        Child->Parent = m_Node;
    Content->FirstChild = nullptr;
    Content->LastChild = nullptr;
    XNodeFree(Content);
    m_Tree->Version++;
    return S_OK;
}

void
XmlNode::SetDocumentUri(
    _In_ std::wstring_view Uri)
{
    XLock Lock(m_Tree->Lock);

    try
    {
        m_Tree->Uri = Uri;
        m_Tree->HasUri = !Uri.empty();
    }
    catch (...)
    {
        m_Tree->HasUri = false;
    }
}

namespace
{
    void
    XmlForgetUri(
        _In_ XTree *Tree)
    {
        XLock Lock(Tree->Lock);

        Tree->HasUri = false;
        Tree->Uri.clear();
    }
}

STDMETHODIMP
XmlNode::LoadXml(
    HSTRING Xml)
{
    return LoadXmlWithSettings(Xml, nullptr);
}

STDMETHODIMP
XmlNode::LoadXmlWithSettings(
    HSTRING Xml,
    wdxd::IXmlLoadSettings *Settings)
{
    XmlParseOptions Options;
    HRESULT Status;

    if (rt::HasEmbeddedNull(Xml))
        return XmlBadCharacter;
    Status = XmlReadLoadSettings(Settings, false, &Options);
    if (FAILED(Status))
        return Status;
    XmlForgetUri(m_Tree.get());
    return LoadText(rt::View(Xml), Options);
}

/* Saving goes through storage file streams, which this module does not drive yet */
STDMETHODIMP
XmlNode::SaveToFileAsync(
    ws::IStorageFile *File,
    wf::IAsyncAction **Operation)
{
    if (!File)
        return E_INVALIDARG;
    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;
    return E_NOTIMPL;
}

STDMETHODIMP
XmlNode::LoadXmlFromBuffer(
    wss::IBuffer *Buffer)
{
    return LoadXmlFromBufferWithSettings(Buffer, nullptr);
}

STDMETHODIMP
XmlNode::LoadXmlFromBufferWithSettings(
    wss::IBuffer *Buffer,
    wdxd::IXmlLoadSettings *Settings)
{
    rt::ComPtr<Windows::Storage::Streams::IBufferByteAccess> Access;
    XmlParseOptions Options;
    BYTE *Bytes = nullptr;
    UINT32 Length = 0;
    HRESULT Status;

    if (!Buffer)
        return E_INVALIDARG;
    Status = Buffer->QueryInterface(__uuidof(Windows::Storage::Streams::IBufferByteAccess), Access.PutVoid());
    if (SUCCEEDED(Status))
        Status = Access->Buffer(&Bytes);
    if (SUCCEEDED(Status))
        Status = Buffer->get_Length(&Length);
    if (SUCCEEDED(Status))
        Status = XmlReadLoadSettings(Settings, false, &Options);
    if (FAILED(Status))
        return Status;

    return XmlTry([&]() -> HRESULT {
        std::wstring Text;
        HRESULT Decoded = XmlDecodeBytes(Bytes, Length, Text);

        if (FAILED(Decoded))
            return Decoded;
        XmlForgetUri(m_Tree.get());
        return LoadText(Text, Options);
    });
}

HRESULT
XmlLoadFromStream(
    _In_ IStream *Stream,
    _In_ const XmlParseOptions &Options,
    _In_ XmlNode *Document)
{
    return XmlTry([&]() -> HRESULT {
        std::vector<BYTE> Bytes;
        std::wstring Text;
        BYTE Chunk[4096];
        HRESULT Status;

        for (;;)
        {
            ULONG Read = 0;

            Status = Stream->Read(Chunk, sizeof(Chunk), &Read);
            if (FAILED(Status))
                return Status;
            Bytes.insert(Bytes.end(), Chunk, Chunk + Read);
            if (Status == S_FALSE || Read == 0)
                break;
        }
        Status = XmlDecodeBytes(Bytes.data(), Bytes.size(), Text);
        if (FAILED(Status))
            return Status;
        return Document->LoadText(Text, Options);
    });
}

HRESULT
XmlCreateDocument(
    _Outptr_ IInspectable **Document)
{
    XTreeRef Tree;
    HRESULT Status;

    *Document = nullptr;
    Status = XTreeCreate(&Tree);
    if (FAILED(Status))
        return Status;
    return XmlWrap(Tree->Document, __uuidof(IInspectable), reinterpret_cast<void **>(Document));
}

namespace
{
    using XmlLoadAsync = rt::AsyncOperation<XmlLoadOperation>;

    /* Waits for a storage operation, pumping COM if this thread is in an apartment that needs it */
    template <class T, class R>
    HRESULT
    XmlAwait(
        _In_ wf::IAsyncOperation<T> *Operation,
        _In_ XmlLoadAsync *Owner,
        _Out_ R *Result)
    {
        using Handler = wf::IAsyncOperationCompletedHandler<T>;
        HANDLE Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        rt::ComPtr<Handler> Callback;
        DWORD Index = 0;
        HRESULT Status;

        if (!Done)
            return HRESULT_FROM_WIN32(GetLastError());
        Owner->SetInner(Operation);
        Callback = rt::MakeDelegate<Handler>([Done](wf::IAsyncOperation<T> *Sender, wf::AsyncStatus State) -> HRESULT {
            UNREFERENCED_PARAMETER(Sender);
            UNREFERENCED_PARAMETER(State);
            SetEvent(Done);
            return S_OK;
        });
        Status = Callback ? Operation->put_Completed(Callback.Get()) : E_OUTOFMEMORY;
        if (SUCCEEDED(Status))
        {
            Status = CoWaitForMultipleHandles(0, INFINITE, 1, &Done, &Index);
            if (Status == RPC_E_NO_SYNC || Status == CO_E_NOTINITIALIZED)
                Status = (WaitForSingleObject(Done, INFINITE) == WAIT_OBJECT_0) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
        }
        if (SUCCEEDED(Status))
            Status = Operation->GetResults(Result);
        CloseHandle(Done);
        Owner->SetInner(nullptr);
        return Status;
    }

    /* One asynchronous load: from a URI through a streamed storage file, or from a file */
    struct XmlLoadWork
    {
        rt::ComPtr<XmlLoadAsync> Operation;
        rt::ComPtr<IInspectable> Document;
        rt::ComPtr<wf::IUriRuntimeClass> Uri;
        rt::ComPtr<ws::IStorageFile> File;
        rt::ComPtr<wdxd::IXmlLoadSettings> Settings;

        HRESULT
        Run()
        {
            rt::ComPtr<ws::IStorageFile> Source = File;
            rt::ComPtr<wf::IAsyncOperation<wss::IRandomAccessStream *>> Open;
            rt::ComPtr<wss::IRandomAccessStream> Stream;
            rt::ComPtr<IStream> Bytes;
            XmlNode *Target = static_cast<XmlNode *>(static_cast<wdxd::IXmlNode *>(Document.Get()));
            XmlParseOptions Options;
            rt::String Location;
            HRESULT Status;

            if (Uri)
            {
                Status = Uri->get_RawUri(Location.Put());
            }
            else
            {
                rt::ComPtr<ws::IStorageItem> Item;

                Status = File->QueryInterface(__uuidof(ws::IStorageItem), Item.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Item->get_Path(Location.Put());
            }
            if (FAILED(Status))
                return Status;
            if (!Location.Empty())
                Target->SetDocumentUri(Location.View());

            if (Uri)
            {
                rt::ComPtr<ws::IStorageFileStatics> Files;
                rt::ComPtr<wf::IAsyncOperation<ws::StorageFile *>> Create;

                Status = RoGetActivationFactory(rt::StringReference(L"Windows.Storage.StorageFile").Get(), __uuidof(ws::IStorageFileStatics), Files.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Files->CreateStreamedFileFromUriAsync(rt::StringReference(L"xml_file.xml").Get(), Uri.Get(), nullptr, Create.Put());
                if (SUCCEEDED(Status))
                    Status = XmlAwait(Create.Get(), Operation.Get(), Source.Put());
                if (FAILED(Status))
                    return Status;
                if (!Source)
                    return E_POINTER;
            }

            Status = Source->OpenAsync(ws::FileAccessMode_Read, Open.Put());
            if (SUCCEEDED(Status))
                Status = XmlAwait(Open.Get(), Operation.Get(), Stream.Put());
            if (SUCCEEDED(Status) && !Stream)
                Status = E_POINTER;
            if (SUCCEEDED(Status))
                Status = CreateStreamOverRandomAccessStream(Stream.Get(), IID_IStream, Bytes.PutVoid());
            if (SUCCEEDED(Status))
                Status = XmlReadLoadSettings(Settings.Get(), true, &Options);
            Settings.Reset();
            if (SUCCEEDED(Status))
                Status = XmlLoadFromStream(Bytes.Get(), Options, Target);
            return Status;
        }
    };

    VOID
    CALLBACK
    XmlLoadCallback(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Context)
    {
        XmlLoadWork *Work = static_cast<XmlLoadWork *>(Context);
        const HRESULT Apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT Status;

        UNREFERENCED_PARAMETER(Instance);

        Status = Work->Run();
        if (SUCCEEDED(Status))
        {
            rt::ComPtr<wdxd::IXmlDocument> Result;

            Status = Work->Document->QueryInterface(__uuidof(wdxd::IXmlDocument), Result.PutVoid());
            if (SUCCEEDED(Status))
                Work->Operation->Complete(Result.Get());
        }
        if (FAILED(Status))
            Work->Operation->Fail(Status);

        delete Work;
        if (SUCCEEDED(Apartment))
            CoUninitialize();
        rt::ObjectCount.fetch_sub(1);
    }

    HRESULT
    XmlStartLoad(
        _In_opt_ wf::IUriRuntimeClass *Uri,
        _In_opt_ ws::IStorageFile *File,
        _In_opt_ wdxd::IXmlLoadSettings *Settings,
        _Outptr_ XmlLoadOperation **Operation)
    {
        XmlLoadWork *Work;
        HRESULT Status;

        if (!Uri && !File)
            return E_INVALIDARG;
        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;

        Work = new (std::nothrow) XmlLoadWork();
        if (!Work)
            return E_OUTOFMEMORY;
        Work->Uri = Uri;
        Work->File = File;
        Work->Settings = Settings;
        Work->Operation = rt::Make<XmlLoadAsync>();
        Status = Work->Operation ? XmlCreateDocument(Work->Document.Put()) : E_OUTOFMEMORY;
        if (FAILED(Status))
        {
            delete Work;
            return Status;
        }

        rt::ComPtr<XmlLoadAsync> Result = Work->Operation;
        rt::ObjectCount.fetch_add(1);
        if (!TrySubmitThreadpoolCallback(XmlLoadCallback, Work, nullptr))
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
            rt::ObjectCount.fetch_sub(1);
            delete Work;
            return Status;
        }
        *Operation = Result.Detach();
        return S_OK;
    }

    class XmlDocumentFactory final : public rt::ActivationFactory<XmlDocumentFactory, wdxd::IXmlDocumentStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Xml.Dom.XmlDocument"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            return XmlCreateDocument(Instance);
        }

        STDMETHODIMP
        LoadFromUriAsync(
            wf::IUriRuntimeClass *Uri,
            XmlLoadOperation **Operation) override
        {
            return LoadFromUriWithSettingsAsync(Uri, nullptr, Operation);
        }

        STDMETHODIMP
        LoadFromUriWithSettingsAsync(
            wf::IUriRuntimeClass *Uri,
            wdxd::IXmlLoadSettings *Settings,
            XmlLoadOperation **Operation) override
        {
            if (!Uri)
                return E_INVALIDARG;
            return XmlStartLoad(Uri, nullptr, Settings, Operation);
        }

        STDMETHODIMP
        LoadFromFileAsync(
            ws::IStorageFile *File,
            XmlLoadOperation **Operation) override
        {
            return LoadFromFileWithSettingsAsync(File, nullptr, Operation);
        }

        STDMETHODIMP
        LoadFromFileWithSettingsAsync(
            ws::IStorageFile *File,
            wdxd::IXmlLoadSettings *Settings,
            XmlLoadOperation **Operation) override
        {
            if (!File)
                return E_INVALIDARG;
            return XmlStartLoad(nullptr, File, Settings, Operation);
        }
    };
}

HRESULT
XmlCreateDocumentFactory(
    _Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<XmlDocumentFactory>(Factory);
}
