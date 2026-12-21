#include <precomp.h>
#include "PanelCatalog.h"
#include <initguid.h>
#include <xmllite.h>

namespace Panel
{
static const WCHAR CatalogUri[] = L"http://schemas.microsoft.com/windows/cpltasks/v1";
static const WCHAR TaskUri[] = L"http://schemas.microsoft.com/windows/tasks/v1";
static const DWORD MaxTaskBytes = 1024 * 1024;

void
FreeTasks(
    _In_opt_ TaskLink *First)
{
    while (First)
    {
        TaskLink *next = First->Next;
        delete First;
        First = next;
    }
}

static HRESULT
OpenTasks(
    _In_z_ PCWSTR Source,
    _COM_Outptr_ IStream **Stream)
{
    *Stream = NULL;
    WCHAR path[MAX_PATH];
    DWORD length = ExpandEnvironmentStringsW(Source, path, ARRAYSIZE(path));
    if (!length || length > ARRAYSIZE(path) || PathIsRelativeW(path) || PathIsUNCW(path))
        return E_INVALIDARG;

    int resource = PathParseIconLocationW(path);
    if (!resource)
    {
        CComPtr<IStream> file;
        HRESULT hr = SHCreateStreamOnFileW(path, STGM_READ | STGM_SHARE_DENY_WRITE, &file);
        if (FAILED(hr))
            return hr;
        STATSTG info;
        hr = file->Stat(&info, STATFLAG_NONAME);
        if (FAILED(hr) || info.cbSize.QuadPart > MaxTaskBytes)
            return E_FAIL;
        *Stream = file.Detach();
        return S_OK;
    }

    if (resource < -65535 || resource > 65535)
        return E_INVALIDARG;
    HMODULE module = LoadLibraryExW(path, NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (!module)
        return E_FAIL;
    PCWSTR id = MAKEINTRESOURCEW(abs(resource));
    HRSRC res = FindResourceW(module, id, L"XML");
    if (!res)
        res = FindResourceW(module, id, RT_RCDATA);
    if (res)
    {
        DWORD bytes = SizeofResource(module, res);
        const BYTE *data = (const BYTE *)LockResource(LoadResource(module, res));
        if (data && bytes && bytes <= MaxTaskBytes)
            *Stream = SHCreateMemStream(data, bytes);
    }
    FreeLibrary(module);
    return *Stream ? S_OK : E_FAIL;
}

template<size_t N>
static bool
Attribute(
    _In_ IXmlReader *Reader,
    _In_z_ PCWSTR Name,
    _Out_writes_(N) WCHAR (&Buffer)[N])
{
    Buffer[0] = 0;
    if (Reader->MoveToAttributeByName(Name, NULL) != S_OK)
        return false;
    PCWSTR value;
    UINT count;
    bool found = Reader->GetValue(&value, &count) == S_OK && count < N;
    if (found)
        StringCchCopyNW(Buffer, N, value, count);
    Reader->MoveToElement();
    return found;
}

static bool
ParseTasks(
    _In_ IXmlReader *Reader,
    _In_z_ PCWSTR AppId,
    _Inout_ TaskLink *&First)
{
    TaskLink **tail = &First;
    TaskLink *task = NULL;
    bool match = false, category = false;
    int group = All;
    enum { Ignore, Caption, Keywords } field = Ignore;
    XmlNodeType type;
    HRESULT hr;
    UINT count = 0;
    while ((hr = Reader->Read(&type)) == S_OK)
    {
        UINT depth;
        if (FAILED(Reader->GetDepth(&depth)) || depth > 32)
            return false;
        if (type == XmlNodeType_EndElement)
        {
            if (depth == 1)
                match = false;
            if (depth == 2)
            {
                category = false;
                task = NULL;
            }
            field = Ignore;
            continue;
        }
        PCWSTR name, uri;
        if (type == XmlNodeType_Text || type == XmlNodeType_CDATA)
        {
            PCWSTR value;
            if (match && task && field != Ignore && Reader->GetValue(&value, NULL) == S_OK)
            {
                WCHAR resolved[512];
                if (*value == L'@')
                {
                    if (FAILED(SHLoadIndirectString(value, resolved, ARRAYSIZE(resolved), NULL)))
                        continue;
                    value = resolved;
                }
                if (field == Caption)
                    StringCchCatW(task->Caption, ARRAYSIZE(task->Caption), value);
                else
                {
                    StringCchCatW(task->Keywords, ARRAYSIZE(task->Keywords), L" ");
                    StringCchCatW(task->Keywords, ARRAYSIZE(task->Keywords), value);
                }
            }
            continue;
        }
        if (type != XmlNodeType_Element || FAILED(Reader->GetLocalName(&name, NULL)) ||
            FAILED(Reader->GetNamespaceUri(&uri, NULL)))
            continue;
        field = Ignore;
        bool catalog = !lstrcmpW(uri, CatalogUri);
        bool action = !lstrcmpW(uri, TaskUri);
        WCHAR value[64];
        if (!depth && (!catalog || lstrcmpW(name, L"applications")))
            return false;
        if (depth == 1)
        {
            match = catalog && !lstrcmpW(name, L"application") && Attribute(Reader, L"id", value) &&
                    !lstrcmpiW(value, AppId);
            continue;
        }
        if (!match)
            continue;
        if (depth == 2)
        {
            task = NULL;
            category = catalog && !lstrcmpW(name, L"category") && Attribute(Reader, L"id", value);
            if (category)
                group = Normalize(_wtoi(value));
            else if (action && !lstrcmpW(name, L"task") && Attribute(Reader, L"id", value))
            {
                GUID id;
                if (value[0] != L'{' || FAILED(IIDFromString(value, &id)))
                    continue;
                if (++count > 512)
                    return false;
                *tail = new TaskLink();
                if (!*tail)
                    return false;
                task = *tail;
                tail = &task->Next;
                StringCchCopyW(task->Id, ARRAYSIZE(task->Id), value);
                task->Unsupported = Attribute(Reader, L"needsElevation", value) &&
                                    lstrcmpiW(value, L"false") && lstrcmpW(value, L"0");
            }
        }
        else if (depth == 3 && category && group > 0 && action && !lstrcmpW(name, L"task") &&
                 Attribute(Reader, L"idref", value))
        {
            for (TaskLink *item = First; item; item = item->Next)
            {
                if (!lstrcmpiW(item->Id, value))
                    item->Groups |= 1u << group;
            }
        }
        else if (depth == 3 && task)
        {
            if (action && !lstrcmpW(name, L"name"))
                field = Caption;
            else if (action && !lstrcmpW(name, L"keywords"))
                field = Keywords;
            else if (action && !lstrcmpW(name, L"controlpanel"))
            {
                Attribute(Reader, L"name", task->Target);
                Attribute(Reader, L"page", task->Page);
            }
            else
                task->Unsupported = true;
        }
    }
    return hr == S_FALSE;
}

TaskLink *
ReadTasks(
    _In_ const Item &Entry)
{
    if (!Entry.TaskSource[0] || !Entry.ClassId[0])
        return NULL;

    CComPtr<IStream> stream;
    CComPtr<IXmlReader> reader;
    if (FAILED(OpenTasks(Entry.TaskSource, &stream)) ||
        FAILED(CreateXmlReader(IID_IXmlReader, (void **)&reader, NULL)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
        FAILED(reader->SetInput(stream)))
        return NULL;

    TaskLink *first = NULL;
    if (!ParseTasks(reader, Entry.ClassId, first))
    {
        FreeTasks(first);
        return NULL;
    }
    TaskLink **at = &first;
    while (*at)
    {
        TaskLink *link = *at;
        Item target;
        if (link->Unsupported || !link->Caption[0] || !link->Target[0] ||
            FAILED(Resolve(link->Target, target)) || !Allowed(target, NULL))
        {
            *at = link->Next;
            delete link;
        }
        else
            at = &link->Next;
    }
    return first;
}
}
