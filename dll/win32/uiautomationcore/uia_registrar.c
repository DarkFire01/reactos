/* Custom UI Automation identifiers */

#include "uia_private.h"

typedef struct
{
    struct list Entry;
    GUID Guid;
    ATOM Atom;
    struct uia_prop_info Property;
    struct uia_event_info Event;
} UIA_IDENTIFIER;

typedef struct
{
    IUIAutomationRegistrar Interface;
    LONG References;
} UIA_REGISTRAR;

typedef struct
{
    struct list Entry;
    GUID Guid;
    GUID Provider;
    GUID Client;
    struct uia_pattern_info Info;
    struct uia_prop_info Available;
    IUIAutomationPatternHandler *Handler;
    UINT PropertyCount;
    UINT EventCount;
    UINT MethodCount;
    INT Members[1];
} UIA_PATTERN;

static SRWLOCK IdentifierLock = SRWLOCK_INIT;
static struct list Identifiers = LIST_INIT(Identifiers);
static struct list Patterns = LIST_INIT(Patterns);
static PATTERNID NextPatternId = 50000;

static
UIA_PATTERN *
FindPattern(
    _In_opt_ const GUID *Guid,
    _In_ PATTERNID Id)
{
    UIA_PATTERN *Item;

    LIST_FOR_EACH_ENTRY(Item, &Patterns, UIA_PATTERN, Entry)
    {
        if (Guid ? IsEqualGUID(Guid, &Item->Guid) : Item->Info.pattern_id == Id)
            return Item;
    }
    return NULL;
}

const struct uia_pattern_info *
UiaCustomPattern(
    _In_opt_ const GUID *Guid,
    _In_ PATTERNID Id)
{
    UIA_PATTERN *Item;

    AcquireSRWLockShared(&IdentifierLock);
    Item = FindPattern(Guid, Id);
    ReleaseSRWLockShared(&IdentifierLock);
    return Item ? &Item->Info : NULL;
}

static
UIA_IDENTIFIER *
FindIdentifier(
    _In_opt_ const GUID *Guid,
    _In_ INT Id)
{
    UIA_IDENTIFIER *Item;

    LIST_FOR_EACH_ENTRY(Item, &Identifiers, UIA_IDENTIFIER, Entry)
    {
        if (Guid ? IsEqualGUID(Guid, &Item->Guid) : Item->Atom == Id)
            return Item;
    }
    return NULL;
}

/* Descriptors have stable addresses until UIAutomationCore unloads. */
const struct uia_prop_info *
UiaCustomProperty(
    _In_opt_ const GUID *Guid,
    _In_ PROPERTYID Id)
{
    UIA_IDENTIFIER *Item;
    const struct uia_prop_info *Property = NULL;

    AcquireSRWLockShared(&IdentifierLock);
    Item = FindIdentifier(Guid, Id);
    if (Item && Item->Property.guid)
        Property = &Item->Property;
    else if (Guid || Id > 50000)
    {
        UIA_PATTERN *Pattern = FindPattern(Guid, Guid ? 0 : Id - 1);
        if (Pattern)
            Property = &Pattern->Available;
    }
    ReleaseSRWLockShared(&IdentifierLock);
    return Property;
}

const struct uia_event_info *
UiaCustomEvent(
    _In_opt_ const GUID *Guid,
    _In_ EVENTID Id)
{
    UIA_IDENTIFIER *Item;
    const struct uia_event_info *Event = NULL;

    AcquireSRWLockShared(&IdentifierLock);
    Item = FindIdentifier(Guid, Id);
    if (Item && Item->Event.guid)
        Event = &Item->Event;
    ReleaseSRWLockShared(&IdentifierLock);
    return Event;
}

void
UiaReleaseIdentifiers(
    _In_ BOOL ProcessExit)
{
    UIA_IDENTIFIER *Item, *Next;
    UIA_PATTERN *Pattern, *Following;

    if (!ProcessExit)
    {
        LIST_FOR_EACH_ENTRY_SAFE(Pattern, Following, &Patterns, UIA_PATTERN, Entry)
        {
            list_remove(&Pattern->Entry);
            IUIAutomationPatternHandler_Release(Pattern->Handler);
            free(Pattern);
        }
    }
    LIST_FOR_EACH_ENTRY_SAFE(Item, Next, &Identifiers, UIA_IDENTIFIER, Entry)
    {
        GlobalDeleteAtom(Item->Atom);
        if (!ProcessExit)
        {
            list_remove(&Item->Entry);
            free(Item);
        }
    }
}

static
HRESULT
RegisterIdentifier(
    _In_ const GUID *Guid,
    _In_ INT Type,
    _Out_ INT *Id)
{
    UIA_IDENTIFIER *Item;
    WCHAR Name[43] = L"UIAE";
    HRESULT Status = S_OK;

    if (!StringFromGUID2(Guid, Name + 4, 39))
        return E_INVALIDARG;
    AcquireSRWLockExclusive(&IdentifierLock);
    Item = FindIdentifier(Guid, 0);
    if (!Item)
    {
        Item = calloc(1, sizeof(*Item));
        if (!Item)
        {
            Status = E_OUTOFMEMORY;
            goto Done;
        }
        Item->Guid = *Guid;
        Item->Atom = GlobalAddAtomW(Name);
        if (!Item->Atom)
        {
            DWORD Error = GetLastError();
            Status = Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
            free(Item);
            goto Done;
        }
        list_add_head(&Identifiers, &Item->Entry);
    }

    if (!Type && !Item->Event.guid)
    {
        Item->Event.guid = &Item->Guid;
        Item->Event.event_id = Item->Atom;
        Item->Event.event_arg_type = EventArgsType_Simple;
    }
    else if (Type && !Item->Property.guid)
    {
        Item->Property.guid = &Item->Guid;
        Item->Property.prop_id = Item->Atom;
        Item->Property.prop_type = PROP_TYPE_ELEM_PROP;
        Item->Property.type = Type;
    }
    else if (Type && Item->Property.type != Type)
    {
        Status = E_INVALIDARG;
        goto Done;
    }
    *Id = Item->Atom;
Done:
    ReleaseSRWLockExclusive(&IdentifierLock);
    return Status;
}

static
HRESULT
WINAPI
RegistrarQuery(
    _In_ IUIAutomationRegistrar *Interface,
    _In_ REFIID Id,
    _COM_Outptr_ void **Object)
{
    if (!Object)
        return E_POINTER;
    *Object = NULL;
    if (!IsEqualIID(Id, &IID_IUnknown) && !IsEqualIID(Id, &IID_IUIAutomationRegistrar))
        return E_NOINTERFACE;
    IUIAutomationRegistrar_AddRef(Interface);
    *Object = Interface;
    return S_OK;
}

static
ULONG
WINAPI
RegistrarAddRef(
    _In_ IUIAutomationRegistrar *Interface)
{
    UIA_REGISTRAR *Registrar = CONTAINING_RECORD(Interface, UIA_REGISTRAR, Interface);
    return InterlockedIncrement(&Registrar->References);
}

static
ULONG
WINAPI
RegistrarRelease(
    _In_ IUIAutomationRegistrar *Interface)
{
    UIA_REGISTRAR *Registrar = CONTAINING_RECORD(Interface, UIA_REGISTRAR, Interface);
    ULONG Count = InterlockedDecrement(&Registrar->References);

    if (!Count)
        free(Registrar);
    return Count;
}

static
HRESULT
WINAPI
RegistrarProperty(
    _In_ IUIAutomationRegistrar *Interface,
    _In_ const struct UIAutomationPropertyInfo *Property,
    _Out_ PROPERTYID *Id)
{
    INT Type, Existing;

    if (!Id)
        return E_POINTER;
    *Id = 0;
    if (!Property || !Property->pProgrammaticName || !Property->pProgrammaticName[0] ||
        IsEqualGUID(&Property->guid, &GUID_NULL))
        return E_INVALIDARG;

    Type = Property->type & ~UIAutomationType_Array;
    if (Type < UIAutomationType_Int || Type > UIAutomationType_Element)
        return E_INVALIDARG;
    Existing = UiaLookupId(AutomationIdentifierType_Property, &Property->guid);
    if (Existing)
    {
        const struct uia_prop_info *Info = uia_prop_info_from_id(Existing);
        if (!Info || Info->type != (INT)Property->type)
            return E_INVALIDARG;
        *Id = Existing;
        return S_OK;
    }
    return RegisterIdentifier(&Property->guid, Property->type, Id);
}

static
HRESULT
WINAPI
RegistrarEvent(
    _In_ IUIAutomationRegistrar *Interface,
    _In_ const struct UIAutomationEventInfo *Event,
    _Out_ EVENTID *Id)
{
    if (!Id)
        return E_POINTER;
    *Id = 0;
    if (!Event || !Event->pProgrammaticName || !Event->pProgrammaticName[0] ||
        IsEqualGUID(&Event->guid, &GUID_NULL))
        return E_INVALIDARG;
    *Id = UiaLookupId(AutomationIdentifierType_Event, &Event->guid);
    if (*Id)
        return S_OK;
    return RegisterIdentifier(&Event->guid, 0, Id);
}

static
HRESULT
WINAPI
RegistrarPattern(
    _In_ IUIAutomationRegistrar *Interface,
    _In_ const struct UIAutomationPatternInfo *Pattern,
    _Out_ PATTERNID *Id,
    _Out_ PROPERTYID *Available,
    _In_ UINT PropertyCount,
    _Out_writes_(PropertyCount) PROPERTYID *Properties,
    _In_ UINT EventCount,
    _Out_writes_(EventCount) EVENTID *Events)
{
    UIA_PATTERN *Item, *Existing;
    UINT Index;
    SIZE_T Count;
    HRESULT Status = S_OK;

    if (!Id || !Available)
        return E_POINTER;
    *Id = 0;
    *Available = 0;
    if ((PropertyCount && !Properties) || (EventCount && !Events))
        return E_INVALIDARG;
    Count = ((SIZE_T)-1 - sizeof(*Item)) / sizeof(INT);
    if (PropertyCount > Count || EventCount > Count - PropertyCount)
        return E_OUTOFMEMORY;
    Count = (SIZE_T)PropertyCount + EventCount;
    if (PropertyCount)
        memset(Properties, 0, PropertyCount * sizeof(*Properties));
    if (EventCount)
        memset(Events, 0, EventCount * sizeof(*Events));

    if (!Pattern || !Pattern->pProgrammaticName || !Pattern->pProgrammaticName[0] ||
        !Pattern->pPatternHandler || IsEqualGUID(&Pattern->guid, &GUID_NULL) ||
        IsEqualGUID(&Pattern->providerInterfaceId, &GUID_NULL) ||
        IsEqualGUID(&Pattern->clientInterfaceId, &GUID_NULL) ||
        Pattern->cProperties != PropertyCount || Pattern->cEvents != EventCount ||
        (PropertyCount && !Pattern->pProperties) || (EventCount && !Pattern->pEvents) ||
        (Pattern->cMethods && !Pattern->pMethods))
        return E_INVALIDARG;

    Item = calloc(1, sizeof(*Item) + Count * sizeof(INT));
    if (!Item)
        return E_OUTOFMEMORY;
    Item->Guid = Pattern->guid;
    Item->Provider = Pattern->providerInterfaceId;
    Item->Client = Pattern->clientInterfaceId;
    Item->Handler = Pattern->pPatternHandler;
    Item->PropertyCount = PropertyCount;
    Item->EventCount = EventCount;
    Item->MethodCount = Pattern->cMethods;
    IUIAutomationPatternHandler_AddRef(Item->Handler);
    for (Index = 0; Index < PropertyCount; ++Index)
    {
        Status = RegistrarProperty(Interface, &Pattern->pProperties[Index], Item->Members + Index);
        if (FAILED(Status))
            goto Cleanup;
    }
    for (Index = 0; Index < EventCount; ++Index)
    {
        Status = RegistrarEvent(Interface, &Pattern->pEvents[Index], Item->Members + PropertyCount + Index);
        if (FAILED(Status))
            goto Cleanup;
    }

    AcquireSRWLockExclusive(&IdentifierLock);
    Existing = FindPattern(&Item->Guid, 0);
    if (Existing)
    {
        if (!IsEqualGUID(&Item->Provider, &Existing->Provider) ||
            !IsEqualGUID(&Item->Client, &Existing->Client) ||
            PropertyCount != Existing->PropertyCount || EventCount != Existing->EventCount ||
            Item->MethodCount != Existing->MethodCount ||
            memcmp(Item->Members, Existing->Members, Count * sizeof(INT)))
            Status = E_INVALIDARG;
    }
    else
    {
        /* A custom pattern and its availability property share a GUID. */
        while (NextPatternId < MAXLONG - 2 && FindIdentifier(NULL, NextPatternId + 1))
            NextPatternId += 2;
        if (NextPatternId >= MAXLONG - 2)
            Status = E_OUTOFMEMORY;
        else if (FindIdentifier(&Item->Guid, 0))
            Status = E_INVALIDARG;
        else
        {
            Item->Info.guid = &Item->Guid;
            Item->Info.pattern_id = NextPatternId;
            Item->Info.pattern_iid = &Item->Provider;
            Item->Available.guid = &Item->Guid;
            Item->Available.prop_id = NextPatternId + 1;
            Item->Available.prop_type = PROP_TYPE_PATTERN_AVAILABLE;
            Item->Available.type = UIAutomationType_Bool;
            Item->Available.pattern_id = NextPatternId;
            NextPatternId += 2;
            list_add_tail(&Patterns, &Item->Entry);
            Existing = Item;
            Item = NULL;
        }
    }
    ReleaseSRWLockExclusive(&IdentifierLock);
    if (SUCCEEDED(Status))
    {
        *Id = Existing->Info.pattern_id;
        *Available = Existing->Available.prop_id;
        if (PropertyCount)
            memcpy(Properties, Existing->Members, PropertyCount * sizeof(*Properties));
        if (EventCount)
            memcpy(Events, Existing->Members + PropertyCount, EventCount * sizeof(*Events));
    }
Cleanup:
    if (Item)
    {
        IUIAutomationPatternHandler_Release(Item->Handler);
        free(Item);
    }
    return Status;
}

static const IUIAutomationRegistrarVtbl RegistrarMethods =
{
    RegistrarQuery,
    RegistrarAddRef,
    RegistrarRelease,
    RegistrarProperty,
    RegistrarEvent,
    RegistrarPattern
};

HRESULT
UiaCreateRegistrar(
    _COM_Outptr_ IUnknown **Object)
{
    UIA_REGISTRAR *Registrar = malloc(sizeof(*Registrar));

    *Object = NULL;
    if (!Registrar)
        return E_OUTOFMEMORY;
    Registrar->Interface.lpVtbl = &RegistrarMethods;
    Registrar->References = 1;
    *Object = (IUnknown *)&Registrar->Interface;
    return S_OK;
}
