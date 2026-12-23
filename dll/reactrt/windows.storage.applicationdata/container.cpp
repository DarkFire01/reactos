/*
 * PROJECT:     ReactOS Windows Storage Application Data
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.ApplicationDataContainer and its settings
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "applicationdata.hpp"

namespace
{
    using ContainerPair = wfc::IKeyValuePair<HSTRING, ws::ApplicationDataContainer *>;
    using ContainerView = wfc::IMapView<HSTRING, ws::ApplicationDataContainer *>;
    using ContainerEntries = std::vector<std::pair<std::wstring, rt::ComPtr<ws::IApplicationDataContainer>>>;

    /* The state container handle, shared by a container and its settings */
    class Handle
    {
    public:
        explicit Handle(
            _In_ AD_CONTAINER Value) noexcept : m_Value(Value)
        {
        }

        ~Handle()
        {
            Close();
        }

        Handle(const Handle &) = delete;
        Handle &operator=(const Handle &) = delete;

        /* Null once the container was closed */
        AD_CONTAINER
        Get() const noexcept
        {
            return m_Value;
        }

        VOID
        Close() noexcept
        {
            AD_CONTAINER Value = m_Value;
            m_Value = nullptr;
            if (Value)
                CloseStateContainer(Value);
        }

    private:
        AD_CONTAINER m_Value;
    };

    using SharedHandle = std::shared_ptr<Handle>;

    HRESULT
    ReadSetting(
        _In_ AD_CONTAINER Container,
        _In_ PCWSTR Name,
        _Outptr_result_maybenull_ IInspectable **Value) noexcept
    {
        DWORD Type = 0;
        UINT32 Length = 0;

        *Value = nullptr;
        if (!ReadStateContainerValue(Container, Name, &Type, nullptr, &Length) && GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            return AdLastError();
        if (Type == AdTypeComposite)
            return AdReadComposite(Container, Name, Value);

        try
        {
            std::vector<BYTE> Data(Length);
            if (!ReadStateContainerValue(Container, Name, &Type, Length ? Data.data() : nullptr, &Length))
                return AdLastError();
            return AdDecodeValue(Type, Data.data(), Length, Value);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    /*
     * The Values of a container: reads and writes go straight to the state container. Iteration
     * and views work on a copy taken when they are asked for.
     */
    class Settings final : public rt::Object<Settings, wfc::IPropertySet, wfc::IObservableMap<HSTRING, IInspectable *>,
                                             wfc::IMap<HSTRING, IInspectable *>, wfc::IIterable<AdPair *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.ApplicationDataContainerSettings"; }

        explicit Settings(
            _In_ SharedHandle Container) : m_Container(std::move(Container)), m_Changed(rt::EventWrap::GlobalTable)
        {
        }

        STDMETHODIMP
        Lookup(
            HSTRING Key,
            IInspectable **Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            const AD_CONTAINER Container = m_Container->Get();
            if (!Container)
                return RO_E_CLOSED;
            const HRESULT Status = ReadSetting(Container, NameOf(Key).c_str(), Value);
            if (Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
                return S_OK;
            return Status;
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            std::vector<std::wstring> Names;

            if (!Size)
                return E_INVALIDARG;
            *Size = 0;
            const AD_CONTAINER Container = m_Container->Get();
            if (!Container)
                return RO_E_CLOSED;
            const HRESULT Status = AdListItems(Container, nullptr, AdItemSetting, &Names);
            if (SUCCEEDED(Status))
                *Size = static_cast<UINT32>(Names.size());
            return Status;
        }

        STDMETHODIMP
        HasKey(
            HSTRING Key,
            boolean *Found) override
        {
            DWORD Type = 0;
            UINT32 Length = 0;

            if (!Found)
                return E_INVALIDARG;
            *Found = FALSE;
            const AD_CONTAINER Container = m_Container->Get();
            if (!Container)
                return RO_E_CLOSED;
            if (ReadStateContainerValue(Container, NameOf(Key).c_str(), &Type, nullptr, &Length) || GetLastError() == ERROR_INSUFFICIENT_BUFFER)
            {
                *Found = TRUE;
                return S_OK;
            }
            const DWORD Error = GetLastError();
            return Error == ERROR_FILE_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32(Error);
        }

        STDMETHODIMP
        GetView(
            wfc::IMapView<HSTRING, IInspectable *> **View) override
        {
            if (!View)
                return E_INVALIDARG;
            *View = nullptr;
            rt::ObservableMap<HSTRING, IInspectable *> Copy;
            const HRESULT Status = Snapshot(&Copy);
            return FAILED(Status) ? Status : Copy.GetView(View);
        }

        /* Windows reports every insert as a replacement; a null value removes the key */
        STDMETHODIMP
        Insert(
            HSTRING Key,
            IInspectable *Value,
            boolean *Replaced) override
        {
            AdValue Stored;
            FILETIME Now;
            HRESULT Status;

            if (!Replaced)
                return E_INVALIDARG;
            *Replaced = FALSE;
            const AD_CONTAINER Container = m_Container->Get();
            if (!Container)
                return RO_E_CLOSED;
            if (!Value)
            {
                Status = Remove(Key);
                if (SUCCEEDED(Status))
                    *Replaced = TRUE;
                return Status;
            }

            const std::wstring Name = NameOf(Key);
            if (AdIsComposite(Value))
            {
                Status = AdWriteComposite(Container, Name.c_str(), Value);
            }
            else
            {
                Status = AdEncodeValue(Value, &Stored);
                if (SUCCEEDED(Status))
                {
                    GetSystemTimeAsFileTime(&Now);
                    if (!WriteStateContainerValue(Container, Name.c_str(), Stored.Type, Stored.Data.data(), static_cast<UINT32>(Stored.Data.size()), &Now))
                        Status = AdLastError();
                }
            }
            if (FAILED(Status))
                return Status;

            *Replaced = TRUE;
            Raise(wfc::CollectionChange_ItemInserted, Key);
            return S_OK;
        }

        STDMETHODIMP
        Remove(
            HSTRING Key) override
        {
            const AD_CONTAINER Container = m_Container->Get();
            if (!Container)
                return RO_E_CLOSED;
            if (!DeleteStateContainerValue(Container, NameOf(Key).c_str()))
            {
                const DWORD Error = GetLastError();
                if (Error != ERROR_FILE_NOT_FOUND && Error != ERROR_OBJECT_NOT_FOUND)
                    return HRESULT_FROM_WIN32(Error);
            }
            Raise(wfc::CollectionChange_ItemRemoved, Key);
            return S_OK;
        }

        STDMETHODIMP
        Clear() override
        {
            std::vector<std::wstring> Names;

            const AD_CONTAINER Container = m_Container->Get();
            if (!Container)
                return RO_E_CLOSED;
            HRESULT Status = AdListItems(Container, nullptr, AdItemSetting, &Names);
            for (size_t Index = 0; SUCCEEDED(Status) && Index < Names.size(); Index++)
            {
                if (!DeleteStateContainerValue(Container, Names[Index].c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
                    Status = AdLastError();
            }
            if (SUCCEEDED(Status))
                Raise(wfc::CollectionChange_Reset, nullptr);
            return Status;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<AdPair *> **Iterator) override
        {
            if (!Iterator)
                return E_INVALIDARG;
            *Iterator = nullptr;
            rt::ObservableMap<HSTRING, IInspectable *> Copy;
            const HRESULT Status = Snapshot(&Copy);
            return FAILED(Status) ? Status : Copy.First(Iterator);
        }

        STDMETHODIMP
        add_MapChanged(
            wfc::IMapChangedEventHandler<HSTRING, IInspectable *> *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Changed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_MapChanged(
            EventRegistrationToken Token) override
        {
            return m_Changed.Remove(Token);
        }

    private:
        static std::wstring
        NameOf(
            _In_ HSTRING Key)
        {
            return std::wstring(rt::View(Key));
        }

        HRESULT
        Snapshot(
            _Inout_ rt::ObservableMap<HSTRING, IInspectable *> *Copy) noexcept
        {
            std::vector<std::wstring> Names;

            const AD_CONTAINER Container = m_Container->Get();
            if (!Container)
                return RO_E_CLOSED;
            HRESULT Status = AdListItems(Container, nullptr, AdItemSetting, &Names);
            for (size_t Index = 0; SUCCEEDED(Status) && Index < Names.size(); Index++)
            {
                rt::ComPtr<IInspectable> Value;
                rt::String Key;
                boolean Replaced = FALSE;
                Status = ReadSetting(Container, Names[Index].c_str(), Value.Put());
                if (SUCCEEDED(Status))
                    Status = Key.Set(Names[Index]);
                if (SUCCEEDED(Status))
                    Status = Copy->Insert(nullptr, Key.Get(), Value.Get(), &Replaced);
            }
            return Status;
        }

        VOID
        Raise(
            _In_ wfc::CollectionChange Change,
            _In_opt_ HSTRING Key) noexcept
        {
            if (m_Changed.Empty())
                return;
            rt::String Stored;
            if (Key && FAILED(Stored.Set(rt::View(Key))))
                return;
            rt::ComPtr<wfc::IMapChangedEventArgs<HSTRING>> Args =
                rt::Adopt<wfc::IMapChangedEventArgs<HSTRING>>(new (std::nothrow) rt::MapChangedEventArgs<HSTRING>(Change, Stored, true));
            if (Args)
                m_Changed.Invoke(static_cast<wfc::IObservableMap<HSTRING, IInspectable *> *>(this), Args.Get());
        }

        SharedHandle m_Container;
        rt::EventSource<wfc::IMapChangedEventHandler<HSTRING, IInspectable *>> m_Changed;
    };

    class ContainerEntry final : public rt::Object<ContainerEntry, ContainerPair>
    {
    public:
        static const wchar_t *ClassName()
        {
            return L"Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Storage.ApplicationDataContainer>";
        }

        ContainerEntry(
            _In_ const std::wstring &Key,
            _In_ rt::ComPtr<ws::IApplicationDataContainer> Value) : m_Key(Key), m_Value(std::move(Value))
        {
        }

        STDMETHODIMP
        get_Key(
            HSTRING *Key) override
        {
            if (!Key)
                return E_POINTER;
            return WindowsCreateString(m_Key.c_str(), static_cast<UINT32>(m_Key.size()), Key);
        }

        STDMETHODIMP
        get_Value(
            ws::IApplicationDataContainer **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Value.CopyTo(Value);
        }

    private:
        std::wstring m_Key;
        rt::ComPtr<ws::IApplicationDataContainer> m_Value;
    };

    class ContainerCursor final : public rt::Object<ContainerCursor, wfc::IIterator<ContainerPair *>>
    {
    public:
        static const wchar_t *ClassName()
        {
            return L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Storage.ApplicationDataContainer>>";
        }

        explicit ContainerCursor(
            _In_ std::shared_ptr<const ContainerEntries> Entries) : m_Entries(std::move(Entries))
        {
        }

        STDMETHODIMP
        get_Current(
            ContainerPair **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            if (m_Index >= m_Entries->size())
                return E_BOUNDS;
            const auto &Entry = (*m_Entries)[m_Index];
            try
            {
                return rt::MakeAs<ContainerPair>(new (std::nothrow) ContainerEntry(Entry.first, Entry.second), Current);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = m_Index < m_Entries->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            if (m_Index < m_Entries->size())
                m_Index++;
            *HasCurrent = m_Index < m_Entries->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            ContainerPair **Items,
            UINT32 *Count) override
        {
            if (!Count || (Capacity && !Items))
                return E_POINTER;
            *Count = 0;
            while (*Count < Capacity && m_Index < m_Entries->size())
            {
                const HRESULT Status = get_Current(&Items[*Count]);
                if (FAILED(Status))
                    return Status;
                (*Count)++;
                m_Index++;
            }
            return S_OK;
        }

    private:
        std::shared_ptr<const ContainerEntries> m_Entries;
        size_t m_Index = 0;
    };

    /* The child containers of a container as they were when Containers was read */
    class Containers final : public rt::Object<Containers, ContainerView, wfc::IIterable<ContainerPair *>>
    {
    public:
        static const wchar_t *ClassName()
        {
            return L"Windows.Foundation.Collections.IMapView`2<String, Windows.Storage.ApplicationDataContainer>";
        }

        explicit Containers(
            _In_ std::shared_ptr<const ContainerEntries> Entries) : m_Entries(std::move(Entries))
        {
        }

        STDMETHODIMP
        Lookup(
            HSTRING Key,
            ws::IApplicationDataContainer **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            const auto *Entry = Find(Key);
            if (!Entry)
                return E_BOUNDS;
            return Entry->second.CopyTo(Value);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_Entries->size());
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            HSTRING Key,
            boolean *Found) override
        {
            if (!Found)
                return E_POINTER;
            *Found = Find(Key) != nullptr;
            return S_OK;
        }

        STDMETHODIMP
        Split(
            ContainerView **First,
            ContainerView **Second) override
        {
            if (!First || !Second)
                return E_POINTER;
            *First = nullptr;
            *Second = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<ContainerPair *> **Iterator) override
        {
            if (!Iterator)
                return E_POINTER;
            *Iterator = nullptr;
            try
            {
                return rt::MakeAs<wfc::IIterator<ContainerPair *>>(new (std::nothrow) ContainerCursor(m_Entries), Iterator);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        const std::pair<std::wstring, rt::ComPtr<ws::IApplicationDataContainer>> *
        Find(
            _In_ HSTRING Key) const noexcept
        {
            const std::wstring_view Wanted = rt::View(Key);
            for (const auto &Entry : *m_Entries)
            {
                if (CompareStringOrdinal(Entry.first.c_str(), static_cast<int>(Entry.first.size()), Wanted.data(), static_cast<int>(Wanted.size()), TRUE) == CSTR_EQUAL)
                    return &Entry;
            }
            return nullptr;
        }

        std::shared_ptr<const ContainerEntries> m_Entries;
    };

    class Container final : public rt::Object<Container, ws::IApplicationDataContainer, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.ApplicationDataContainer"; }

        Container(
            _In_ AD_CONTAINER Value,
            _In_ std::wstring_view Name,
            _In_ ws::ApplicationDataLocality Locality) :
            m_Name(Name),
            m_Locality(Locality),
            m_Handle(std::make_shared<Handle>(Value))
        {
        }

        STDMETHODIMP
        get_Name(
            HSTRING *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            return WindowsCreateString(m_Name.c_str(), static_cast<UINT32>(m_Name.size()), Value);
        }

        STDMETHODIMP
        get_Locality(
            ws::ApplicationDataLocality *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_Locality;
            return S_OK;
        }

        STDMETHODIMP
        get_Values(
            wfc::IPropertySet **Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            std::scoped_lock Guard(m_Lock);
            if (!m_Handle->Get())
                return RO_E_CLOSED;
            if (!m_Values)
            {
                try
                {
                    m_Values = rt::Adopt<wfc::IPropertySet>(new (std::nothrow) Settings(m_Handle));
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                if (!m_Values)
                    return E_OUTOFMEMORY;
            }
            return m_Values.CopyTo(Value);
        }

        STDMETHODIMP
        get_Containers(
            ContainerView **Value) override
        {
            std::vector<std::wstring> Names;

            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            const AD_CONTAINER Parent = m_Handle->Get();
            if (!Parent)
                return RO_E_CLOSED;

            try
            {
                auto Entries = std::make_shared<ContainerEntries>();
                HRESULT Status = AdListItems(Parent, nullptr, AdItemContainer, &Names);
                for (size_t Index = 0; SUCCEEDED(Status) && Index < Names.size(); Index++)
                {
                    rt::ComPtr<ws::IApplicationDataContainer> Child;
                    Status = OpenChild(Names[Index], AdDispositionOpen, Child.Put());
                    if (SUCCEEDED(Status))
                        Entries->emplace_back(Names[Index], Child);
                }
                if (FAILED(Status))
                    return Status;
                return rt::MakeAs<ContainerView>(new (std::nothrow) Containers(Entries), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        CreateContainer(
            HSTRING Name,
            ws::ApplicationDataCreateDisposition Disposition,
            ws::IApplicationDataContainer **Result) override
        {
            if (!Result)
                return E_INVALIDARG;
            *Result = nullptr;
            if (Disposition != ws::ApplicationDataCreateDisposition_Always && Disposition != ws::ApplicationDataCreateDisposition_Existing)
                return E_INVALIDARG;
            try
            {
                return OpenChild(std::wstring(rt::View(Name)),
                                 Disposition == ws::ApplicationDataCreateDisposition_Always ? AdDispositionCreate : AdDispositionOpen, Result);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        DeleteContainer(
            HSTRING Name) override
        {
            const AD_CONTAINER Parent = m_Handle->Get();
            if (!Parent)
                return RO_E_CLOSED;
            try
            {
                const std::wstring Child(rt::View(Name));
                if (!DeleteStateContainer(Parent, Child.c_str()))
                {
                    const DWORD Error = GetLastError();
                    return Error == ERROR_FILE_NOT_FOUND ? S_OK : HRESULT_FROM_WIN32(Error);
                }
                return S_OK;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        Close() override
        {
            m_Handle->Close();
            return S_OK;
        }

    private:
        HRESULT
        OpenChild(
            _In_ const std::wstring &Name,
            _In_ DWORD Disposition,
            _Outptr_ ws::IApplicationDataContainer **Result) noexcept
        {
            const AD_CONTAINER Parent = m_Handle->Get();
            if (!Parent)
                return RO_E_CLOSED;
            AD_CONTAINER Child = CreateStateSubcontainer(Parent, Name.c_str(), Disposition);
            if (!Child)
                return AdLastError();
            return AdCreateContainer(Child, Name, m_Locality, Result);
        }

        std::mutex m_Lock;
        std::wstring m_Name;
        ws::ApplicationDataLocality m_Locality;
        SharedHandle m_Handle;
        rt::ComPtr<wfc::IPropertySet> m_Values;
    };
}

HRESULT
AdCreateContainer(
    _In_ AD_CONTAINER Handle,
    _In_ std::wstring_view Name,
    _In_ ws::ApplicationDataLocality Locality,
    _Outptr_ ws::IApplicationDataContainer **Result) noexcept
{
    Container *Created;

    *Result = nullptr;
    try
    {
        Created = new (std::nothrow) Container(Handle, Name, Locality);
    }
    catch (...)
    {
        Created = nullptr;
    }
    if (!Created)
    {
        CloseStateContainer(Handle);
        return E_OUTOFMEMORY;
    }
    return rt::MakeAs<ws::IApplicationDataContainer>(Created, Result);
}
