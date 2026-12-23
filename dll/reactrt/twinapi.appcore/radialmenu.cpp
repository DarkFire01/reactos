/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Input RadialControllerMenu, RadialControllerMenuItem and RadialControllerConfiguration
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "viewabi.hpp"

#include <shared_mutex>

extern "C" IMAGE_DOS_HEADER __ImageBase;

/* objbase.h has no declaration of it yet */
extern "C"
HRESULT
WINAPI
CoCancelCall(
    _In_ DWORD ThreadId,
    _In_ ULONG Timeout);

/*
 * Hand-written from the Windows SDK and the Windows 11 26100 twinapi.appcore.dll: same IIDs, method
 * order and parameters. Stream references are passed as IInspectable since this module never looks into them.
 */
namespace rdm
{
    struct IRadialControllerMenuItem;
    struct IMenuItemObservableVector;
    struct IKindIterable;

    struct __declspec(uuid("575933df-34fe-4480-af15-07691f3d5d9b")) __declspec(novtable) IVectorChangedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CollectionChange(wfc::CollectionChange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Index(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("5c90d6fb-e4f8-5be2-8544-9de33f82c41a")) __declspec(novtable) IMenuItemInvokedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IRadialControllerMenuItem *Sender, IInspectable *Args) = 0;
    };

    struct __declspec(uuid("c80fc98d-ad0b-4c9c-8f2f-136a2373a6ba")) __declspec(novtable) IRadialControllerMenuItem : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DisplayText(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Tag(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Tag(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Invoked(IMenuItemInvokedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Invoked(EventRegistrationToken Token) = 0;
    };

    /* What the menu reads from its items */
    struct __declspec(uuid("82d85228-c737-4aa5-8168-7fcd0835c87c")) __declspec(novtable) IMenuItemInternal : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InternalId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InternalId(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KnownIcon(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Icon(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Glyph(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontFamily(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FontFileUri(wf::IUriRuntimeClass **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Invoke() = 0;
    };

    struct __declspec(uuid("249e0887-d842-4524-9df8-e0d647edc887")) __declspec(novtable) IRadialControllerMenuItemStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateFromIcon(HSTRING DisplayText, IInspectable *Icon, IRadialControllerMenuItem **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateFromKnownIcon(HSTRING DisplayText, INT32 Icon, IRadialControllerMenuItem **Result) = 0;
    };

    struct __declspec(uuid("0cbb70be-7e3e-48bd-be04-2c7fcaa9c1ff")) __declspec(novtable) IRadialControllerMenuItemStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateFromFontGlyph(HSTRING DisplayText, HSTRING Glyph, HSTRING FontFamily, IRadialControllerMenuItem **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateFromFontGlyphWithUri(HSTRING DisplayText, HSTRING Glyph, HSTRING FontFamily, wf::IUriRuntimeClass *FontUri,
                                                                     IRadialControllerMenuItem **Result) = 0;
    };

    /* IIterator<RadialControllerMenuItem> */
    struct __declspec(uuid("5a773e24-d968-535e-969a-76ce3602a637")) __declspec(novtable) IMenuItemIterator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Current(IRadialControllerMenuItem **Current) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE MoveNext(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Capacity, IRadialControllerMenuItem **Items, UINT32 *Actual) = 0;
    };

    /* IIterable<RadialControllerMenuItem> */
    struct __declspec(uuid("1aa752b3-dc11-5bce-b2b9-cd1bf8f235be")) __declspec(novtable) IMenuItemIterable : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE First(IMenuItemIterator **Iterator) = 0;
    };

    /* IVectorView<RadialControllerMenuItem> */
    struct __declspec(uuid("b91a7342-3fcb-512b-aef1-fda4712e5817")) __declspec(novtable) IMenuItemVectorView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, IRadialControllerMenuItem **Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(IRadialControllerMenuItem *Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, IRadialControllerMenuItem **Items, UINT32 *Actual) = 0;
    };

    /* IVector<RadialControllerMenuItem> */
    struct __declspec(uuid("bfde94e7-70f8-5cc0-98e2-8c0f8ce524ab")) __declspec(novtable) IMenuItemVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, IRadialControllerMenuItem **Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetView(IMenuItemVectorView **View) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(IRadialControllerMenuItem *Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAt(UINT32 Index, IRadialControllerMenuItem *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE InsertAt(UINT32 Index, IRadialControllerMenuItem *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAt(UINT32 Index) = 0;
        virtual HRESULT STDMETHODCALLTYPE Append(IRadialControllerMenuItem *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAtEnd() = 0;
        virtual HRESULT STDMETHODCALLTYPE Clear() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, IRadialControllerMenuItem **Items, UINT32 *Actual) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReplaceAll(UINT32 Count, IRadialControllerMenuItem **Items) = 0;
    };

    /* VectorChangedEventHandler<RadialControllerMenuItem> */
    struct __declspec(uuid("f90cbee3-8c33-5904-81f3-1e904aaf374a")) __declspec(novtable) IMenuItemVectorChangedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IMenuItemObservableVector *Sender, IVectorChangedEventArgs *Args) = 0;
    };

    /* IObservableVector<RadialControllerMenuItem> */
    struct __declspec(uuid("80c7043b-73ef-5141-839d-b61484171e03")) __declspec(novtable) IMenuItemObservableVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_VectorChanged(IMenuItemVectorChangedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_VectorChanged(EventRegistrationToken Token) = 0;
    };

    /* IIterator<RadialControllerSystemMenuItemKind> */
    struct __declspec(uuid("3fbc1858-a43e-54dc-b0e2-8b098bddacf6")) __declspec(novtable) IKindIterator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Current(INT32 *Current) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE MoveNext(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Capacity, INT32 *Items, UINT32 *Actual) = 0;
    };

    /* IIterable<RadialControllerSystemMenuItemKind> */
    struct __declspec(uuid("4516010f-fd98-5e1d-bf3f-aeaf79f1f3da")) __declspec(novtable) IKindIterable : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE First(IKindIterator **Iterator) = 0;
    };

    /* IVectorView<RadialControllerSystemMenuItemKind> */
    struct __declspec(uuid("dd29cfe2-a92f-5266-be5f-5d4407fd8580")) __declspec(novtable) IKindVectorView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, INT32 *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(INT32 Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, INT32 *Items, UINT32 *Actual) = 0;
    };

    /* IVector<RadialControllerSystemMenuItemKind> */
    struct __declspec(uuid("be61f6bf-0d38-5a33-8ae6-43498ec7ce92")) __declspec(novtable) IKindVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, INT32 *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetView(IKindVectorView **View) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(INT32 Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAt(UINT32 Index, INT32 Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE InsertAt(UINT32 Index, INT32 Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAt(UINT32 Index) = 0;
        virtual HRESULT STDMETHODCALLTYPE Append(INT32 Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAtEnd() = 0;
        virtual HRESULT STDMETHODCALLTYPE Clear() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, INT32 *Items, UINT32 *Actual) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReplaceAll(UINT32 Count, INT32 *Items) = 0;
    };

    struct __declspec(uuid("8506b35d-f640-4412-aba0-bad077e5ea8a")) __declspec(novtable) IRadialControllerMenu : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Items(IMenuItemVector **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSelectedMenuItem(IRadialControllerMenuItem **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SelectMenuItem(IRadialControllerMenuItem *MenuItem) = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySelectPreviouslySelectedMenuItem(boolean *Result) = 0;
    };

    /* The window a menu belongs to, for the application controller */
    struct __declspec(uuid("ea0e43b7-545f-4312-bb36-1e2f77f16f86")) __declspec(novtable) IRadialMenuPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Window(UINT64 *Value) = 0;
    };

    /* What Windows.UI's RadialController asks the "Windows.UI.Input.RadialControllerMenu" factory for */
    struct __declspec(uuid("fb518206-2fd1-47a1-8365-6703a543a391")) __declspec(novtable) IRadialMenuFactoryPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateForController(UINT64 InputSink, HWND Window, IRadialControllerMenu **Menu) = 0;
    };

    /* Only get_Menu is used here */
    struct __declspec(uuid("3055d1c8-df51-43d4-b23b-0e1037467a09")) __declspec(novtable) IRadialController : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Menu(IRadialControllerMenu **Value) = 0;
    };

    struct __declspec(uuid("973fd148-efb0-4e95-ac89-f48a9099b019")) __declspec(novtable) IRadialInputSink : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InputSink(UINT64 *Value) = 0;
    };

    struct __declspec(uuid("a6b79ecb-6a52-4430-910c-56370a9d6b42")) __declspec(novtable) IRadialControllerConfiguration : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE SetDefaultMenuItems(IKindIterable *Buttons) = 0;
        virtual HRESULT STDMETHODCALLTYPE ResetToDefaultMenuItems() = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySelectDefaultMenuItem(INT32 Type, boolean *Result) = 0;
    };

    struct __declspec(uuid("3d577ef7-3cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerConfiguration2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE put_ActiveControllerWhenMenuIsSuppressed(IRadialController *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ActiveControllerWhenMenuIsSuppressed(IRadialController **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsMenuSuppressed(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsMenuSuppressed(boolean *Value) = 0;
    };

    struct __declspec(uuid("86c2633e-6199-4d4a-a204-3b395fcc497c")) __declspec(novtable) IRadialConfigurationInternal : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE RefreshConnectionToShell() = 0;
    };

    struct __declspec(uuid("79b6b0e5-069a-4486-a99d-8db772b9642f")) __declspec(novtable) IRadialControllerConfigurationStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IRadialControllerConfiguration **Configuration) = 0;
    };

    struct __declspec(uuid("53e08b17-e205-48d3-9caf-80ff47c4d7c7")) __declspec(novtable) IRadialControllerConfigurationStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE put_AppController(IRadialController *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AppController(IRadialController **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsAppControllerEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsAppControllerEnabled(boolean *Value) = 0;
    };

    /* um/RadialControllerInterop.h */
    struct __declspec(uuid("787cdaac-3186-476d-87e4-b9374a7b9970")) __declspec(novtable) IRadialControllerConfigurationInterop : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForWindow(HWND Window, REFIID Iid, void **Object) = 0;
    };

    /* EventHandler<Object> */
    struct __declspec(uuid("c50898f6-c536-5f47-8583-8b2c2438a13b")) __declspec(novtable) IObjectEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, IInspectable *Args) = 0;
    };

    /* What the shell passes when the user picks an item of the menu */
    struct __declspec(uuid("314d5a50-0725-4192-b2d0-7ab185c40092")) __declspec(novtable) IMenuInvokedArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ItemId(UINT32 *Value) = 0;
    };

    /* The shell side of the radial menu, a service of the immersive shell broker */
    struct __declspec(uuid("c0cc0db0-9fb8-4095-88e2-faa91590f02d")) __declspec(novtable) IRadialMenuBroker : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Register(HWND Window, UINT64 InputSink, IObjectEventHandler *Invoked, UINT32 *MenuId, UINT64 *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE Unregister(HWND Window, UINT32 MenuId, UINT64 Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddKnownIconItem(HWND Window, UINT32 MenuId, UINT32 Index, HSTRING Text, UINT32 ItemId, INT32 Icon) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddIconItem(HWND Window, UINT32 MenuId, UINT32 Index, HSTRING Text, UINT32 ItemId, IInspectable *Icon) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddFontGlyphItem(HWND Window, UINT32 MenuId, UINT32 Index, HSTRING Text, UINT32 ItemId, HSTRING Glyph,
                                                           HSTRING FontFamily, wf::IUriRuntimeClass *FontUri) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveItem(HWND Window, UINT32 MenuId, UINT32 ItemId) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearItems(HWND Window, UINT32 MenuId) = 0;
        virtual HRESULT STDMETHODCALLTYPE SelectItem(HWND Window, UINT32 MenuId, UINT32 ItemId, boolean *Selected) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSelectedItem(HWND Window, UINT32 *MenuId, UINT32 *ItemId) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetDefaultItems(HWND Window, IKindIterable *Kinds) = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySelectDefaultItem(HWND Window, INT32 Kind, boolean *Selected) = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySelectPreviousItem(HWND Window, boolean *Selected) = 0;
        virtual HRESULT STDMETHODCALLTYPE ResetDefaultItems(HWND Window) = 0;
        virtual HRESULT STDMETHODCALLTYPE ItemInvoked(UINT64 InputSink) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetMenuSuppressed(HWND Window, boolean Suppressed) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAppControllerEnabled(HWND Window, boolean Enabled) = 0;
    };

    struct __declspec(uuid("9767060c-9476-42e2-8f7b-2f10fd13765c")) __declspec(novtable) IShellBrokerRoot : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Reserved3() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved4() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved5() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved8() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved9() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved10() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved11() = 0;
        virtual HRESULT STDMETHODCALLTYPE QueryService(REFGUID Service, REFIID Iid, void **Object) = 0;
    };

    struct IFileOperation;

    /* AsyncOperationCompletedHandler<StorageFile> */
    struct __declspec(uuid("e521c894-2c26-5946-9e61-2b5e188d01ed")) __declspec(novtable) IFileOperationHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IFileOperation *Operation, wf::AsyncStatus Status) = 0;
    };

    /* IAsyncOperation<StorageFile> */
    struct __declspec(uuid("5e52f8ce-aced-5a42-95b4-f674dd84885e")) __declspec(novtable) IFileOperation : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE put_Completed(IFileOperationHandler *Handler) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Completed(IFileOperationHandler **Handler) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetResults(IInspectable **File) = 0;
    };

    struct __declspec(uuid("5984c710-daf2-43c8-8bb4-a4d3eacfd03f")) __declspec(novtable) IStorageFileStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetFileFromApplicationUriAsync(wf::IUriRuntimeClass *Uri, IFileOperation **Operation) = 0;
    };
}

namespace
{
    using namespace rdm;

    /* {228826af-02e1-4226-a9e0-99a855e455a6} */
    const CLSID ShellBrokerClass = { 0x228826af, 0x02e1, 0x4226, { 0xa9, 0xe0, 0x99, 0xa8, 0x55, 0xe4, 0x55, 0xa6 } };

    /* "Icon is invalid.", which every rejected item creation reports */
    constexpr UINT InvalidItemMessage = 8500;

    /* How long SetDefaultMenuItems waits on the shell before it cancels the call */
    constexpr DWORD ShellCallTimeout = 3000;

    /* COWAIT_DISPATCH_CALLS, which this objbase.h does not list yet */
    constexpr DWORD WaitDispatchCalls = 0x8;

    HRESULT
    GetRadialBroker(
        _Out_ rt::ComPtr<IRadialMenuBroker> &Broker) noexcept
    {
        rt::ComPtr<IShellBrokerRoot> Root;

        Broker.Reset();
        HRESULT Status = CoCreateInstance(ShellBrokerClass, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_NO_CODE_DOWNLOAD,
                                          __uuidof(IShellBrokerRoot), Root.PutVoid());
        if (FAILED(Status))
            return Status;
        return Root->QueryService(__uuidof(IRadialMenuBroker), __uuidof(IRadialMenuBroker), Broker.PutVoid());
    }

    /* Reports Status with the item creation message from the string table */
    HRESULT
    RejectItem(
        _In_ HRESULT Status) noexcept
    {
        WCHAR Message[128];
        const int Length = LoadStringW(reinterpret_cast<HINSTANCE>(&__ImageBase), InvalidItemMessage, Message, ARRAYSIZE(Message));

        if (Length > 0)
            RoOriginateErrorW(Status, static_cast<UINT>(Length), Message);
        return Status;
    }

    /* Text the shell can take has to convert to UTF-8 without loss */
    bool
    IsTextUsable(
        _In_opt_ HSTRING Text) noexcept
    {
        return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, WindowsGetStringRawBuffer(Text, nullptr), -1, nullptr, 0, nullptr, nullptr) != 0;
    }

    bool
    IsGlyphUsable(
        _In_opt_ HSTRING Glyph,
        _In_opt_ HSTRING FontFamily) noexcept
    {
        if (!Glyph || !FontFamily)
            return false;
        if (!WindowsGetStringLen(Glyph) || !WindowsGetStringLen(FontFamily))
            return false;
        return IsTextUsable(Glyph) && IsTextUsable(FontFamily);
    }

    /* Cancels the calling thread's outgoing COM call if it is still running after a while */
    class CallTimeout
    {
    public:
        CallTimeout() noexcept : m_Thread(GetCurrentThreadId())
        {
            m_Enabled = SUCCEEDED(CoEnableCallCancellation(nullptr));
            if (m_Enabled)
                CreateTimerQueueTimer(&m_Timer, nullptr, Expired, this, ShellCallTimeout, 1000, 0);
        }

        ~CallTimeout()
        {
            if (!m_Enabled)
                return;
            CoDisableCallCancellation(nullptr);
            if (m_Timer)
                DeleteTimerQueueTimer(nullptr, m_Timer, INVALID_HANDLE_VALUE);
        }

        CallTimeout(const CallTimeout &) = delete;
        CallTimeout &operator=(const CallTimeout &) = delete;

    private:
        static VOID CALLBACK
        Expired(
            _In_ PVOID Context,
            _In_ BOOLEAN Fired)
        {
            UNREFERENCED_PARAMETER(Fired);
            CoCancelCall(static_cast<CallTimeout *>(Context)->m_Thread, 0);
        }

        DWORD m_Thread;
        bool m_Enabled = false;
        HANDLE m_Timer = nullptr;
    };

    /* Waits for a StorageFile operation, dispatching COM calls meanwhile */
    HRESULT
    WaitForFile(
        _In_ IFileOperation *Operation) noexcept
    {
        struct Completion
        {
            HANDLE Event = nullptr;
            std::atomic<wf::AsyncStatus> Status{ wf::AsyncStatus_Started };

            ~Completion()
            {
                if (Event)
                    CloseHandle(Event);
            }
        };

        std::shared_ptr<Completion> State;
        try
        {
            State = std::make_shared<Completion>();
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        State->Event = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS);
        if (!State->Event)
            return HRESULT_FROM_WIN32(GetLastError());

        rt::ComPtr<IFileOperationHandler> Handler = AcMakeHandler<IFileOperationHandler>(
            [State](IFileOperation *, wf::AsyncStatus Status) -> HRESULT
            {
                State->Status = Status;
                SetEvent(State->Event);
                return S_OK;
            });
        if (!Handler)
            return E_OUTOFMEMORY;

        HRESULT Status = Operation->put_Completed(Handler.Get());
        if (FAILED(Status))
            return Status;

        HANDLE Event = State->Event;
        DWORD Signaled = 0;
        Status = CoWaitForMultipleHandles(WaitDispatchCalls, INFINITE, 1, &Event, &Signaled);
        if (FAILED(Status) || State->Status == wf::AsyncStatus_Completed)
            return Status;

        rt::ComPtr<wf::IAsyncInfo> Info;
        if (SUCCEEDED(Operation->QueryInterface(__uuidof(wf::IAsyncInfo), Info.PutVoid())))
            Info->get_ErrorCode(&Status);
        return Status;
    }

    HRESULT
    CheckFontExtension(
        _In_ wf::IUriRuntimeClass *Uri) noexcept
    {
        rt::String Extension;

        HRESULT Status = Uri->get_Extension(Extension.Put());
        if (FAILED(Status))
            return Status;
        if (Extension.Empty())
            return E_INVALIDARG;

        PCWSTR Text = WindowsGetStringRawBuffer(Extension.Get(), nullptr);
        if (_wcsicmp(Text, L".ttf") == 0 || _wcsicmp(Text, L".otf") == 0)
            return S_OK;
        return E_INVALIDARG;
    }

    /* A packaged font has to resolve to a file of the package; a loose font has to be a TrueType or OpenType file */
    HRESULT
    CheckFontUri(
        _In_ wf::IUriRuntimeClass *Uri) noexcept
    {
        rt::String Scheme;
        INT32 Order = -1;

        HRESULT Status = Uri->get_SchemeName(Scheme.Put());
        if (FAILED(Status))
            return Status;

        Status = WindowsCompareStringOrdinal(Scheme.Get(), rt::StringReference(L"ms-appx").Get(), &Order);
        if (FAILED(Status))
            return Status;
        if (Order != 0)
        {
            Status = WindowsCompareStringOrdinal(Scheme.Get(), rt::StringReference(L"file").Get(), &Order);
            if (FAILED(Status))
                return Status;
            if (Order != 0)
                return E_INVALIDARG;
            return CheckFontExtension(Uri);
        }

        rt::ComPtr<IStorageFileStatics> Files;
        Status = RoGetActivationFactory(rt::StringReference(L"Windows.Storage.StorageFile").Get(), __uuidof(IStorageFileStatics), Files.PutVoid());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IFileOperation> Operation;
        Status = Files->GetFileFromApplicationUriAsync(Uri, Operation.Put());
        if (FAILED(Status))
            return Status;

        Status = WaitForFile(Operation.Get());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<IInspectable> File;
        return Operation->GetResults(File.Put());
    }

    /*
     * Shared storage of the collections below. Views and iterators made from a list stop working with
     * E_CHANGED_STATE once the list changes.
     */
    struct MenuItemListTypes
    {
        using Element = IRadialControllerMenuItem *;
        using Vector = IMenuItemVector;
        using View = IMenuItemVectorView;
        using Iterable = IMenuItemIterable;
        using Iterator = IMenuItemIterator;

        static const wchar_t *VectorName() { return L"Windows.Foundation.Collections.IObservableVector`1<Windows.UI.Input.RadialControllerMenuItem>"; }
        static const wchar_t *ViewName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.Input.RadialControllerMenuItem>"; }
        static const wchar_t *IteratorName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.UI.Input.RadialControllerMenuItem>"; }

        static void
        Hold(
            _In_opt_ Element Value) noexcept
        {
            if (Value)
                Value->AddRef();
        }

        static void
        Drop(
            _In_opt_ Element Value) noexcept
        {
            if (Value)
                Value->Release();
        }
    };

    struct KindListTypes
    {
        using Element = INT32;
        using Vector = IKindVector;
        using View = IKindVectorView;
        using Iterable = IKindIterable;
        using Iterator = IKindIterator;

        static const wchar_t *VectorName() { return L"Windows.Foundation.Collections.IVector`1<Windows.UI.Input.RadialControllerSystemMenuItemKind>"; }
        static const wchar_t *ViewName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.Input.RadialControllerSystemMenuItemKind>"; }
        static const wchar_t *IteratorName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.UI.Input.RadialControllerSystemMenuItemKind>"; }

        static void Hold(Element) noexcept {}
        static void Drop(Element) noexcept {}
    };

    template <class Types>
    class ListState
    {
    public:
        using Element = typename Types::Element;

        ListState() = default;
        ListState(const ListState &) = delete;
        ListState &operator=(const ListState &) = delete;

        ~ListState()
        {
            for (Element Item : m_Items)
                Types::Drop(Item);
        }

        UINT32
        Version() noexcept
        {
            std::scoped_lock Guard(m_Lock);
            return m_Version;
        }

        HRESULT
        GetAt(
            _In_opt_ const UINT32 *Expected,
            _In_ UINT32 Index,
            _Out_ Element *Item) noexcept
        {
            if (!Item)
                return E_POINTER;
            *Item = Element{};

            std::scoped_lock Guard(m_Lock);
            if (Expected && *Expected != m_Version)
                return E_CHANGED_STATE;
            if (Index >= m_Items.size())
                return E_BOUNDS;
            *Item = m_Items[Index];
            Types::Hold(*Item);
            return S_OK;
        }

        HRESULT
        Size(
            _In_opt_ const UINT32 *Expected,
            _Out_ UINT32 *Count) noexcept
        {
            if (!Count)
                return E_POINTER;

            std::scoped_lock Guard(m_Lock);
            *Count = 0;
            if (Expected && *Expected != m_Version)
                return E_CHANGED_STATE;
            *Count = static_cast<UINT32>(m_Items.size());
            return S_OK;
        }

        HRESULT
        IndexOf(
            _In_opt_ const UINT32 *Expected,
            _In_ Element Value,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) noexcept
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;

            std::scoped_lock Guard(m_Lock);
            if (Expected && *Expected != m_Version)
                return E_CHANGED_STATE;
            const auto Where = std::find(m_Items.begin(), m_Items.end(), Value);
            if (Where != m_Items.end())
            {
                *Index = static_cast<UINT32>(Where - m_Items.begin());
                *Found = TRUE;
            }
            return S_OK;
        }

        HRESULT
        GetMany(
            _In_opt_ const UINT32 *Expected,
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) Element *Items,
            _Out_ UINT32 *Actual) noexcept
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;

            std::scoped_lock Guard(m_Lock);
            if (Expected && *Expected != m_Version)
                return E_CHANGED_STATE;
            if (Start > m_Items.size())
                return E_BOUNDS;

            const UINT32 Count = std::min<UINT32>(Capacity, static_cast<UINT32>(m_Items.size()) - Start);
            for (UINT32 Offset = 0; Offset < Count; Offset++)
            {
                Items[Offset] = m_Items[Start + Offset];
                Types::Hold(Items[Offset]);
            }
            *Actual = Count;
            return S_OK;
        }

        HRESULT
        SetAt(
            _In_ UINT32 Index,
            _In_ Element Value) noexcept
        {
            std::scoped_lock Guard(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            Types::Hold(Value);
            Types::Drop(std::exchange(m_Items[Index], Value));
            m_Version++;
            return S_OK;
        }

        HRESULT
        InsertAt(
            _In_ UINT32 Index,
            _In_ Element Value) noexcept
        {
            std::scoped_lock Guard(m_Lock);
            return Insert(Index, Value);
        }

        HRESULT
        Append(
            _In_ Element Value,
            _Out_ UINT32 *Index) noexcept
        {
            std::scoped_lock Guard(m_Lock);
            *Index = static_cast<UINT32>(m_Items.size());
            return Insert(*Index, Value);
        }

        HRESULT
        RemoveAt(
            _In_ UINT32 Index) noexcept
        {
            std::scoped_lock Guard(m_Lock);
            return Remove(Index);
        }

        HRESULT
        RemoveAtEnd(
            _Out_ UINT32 *Index) noexcept
        {
            std::scoped_lock Guard(m_Lock);
            if (m_Items.empty())
                return E_BOUNDS;
            *Index = static_cast<UINT32>(m_Items.size() - 1);
            return Remove(*Index);
        }

        void
        Clear() noexcept
        {
            std::vector<Element> Old;
            {
                std::scoped_lock Guard(m_Lock);
                Old.swap(m_Items);
                m_Version++;
            }
            for (Element Item : Old)
                Types::Drop(Item);
        }

        HRESULT
        ReplaceAll(
            _In_ UINT32 Count,
            _In_reads_(Count) Element *Items) noexcept
        {
            std::vector<Element> Fresh;

            if (Count && !Items)
                return E_POINTER;
            try
            {
                Fresh.assign(Items, Items + Count);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            for (Element Item : Fresh)
                Types::Hold(Item);
            {
                std::scoped_lock Guard(m_Lock);
                Fresh.swap(m_Items);
                m_Version++;
            }
            for (Element Item : Fresh)
                Types::Drop(Item);
            return S_OK;
        }

    private:
        HRESULT
        Insert(
            _In_ UINT32 Index,
            _In_ Element Value) noexcept
        {
            if (Index > m_Items.size())
                return E_BOUNDS;
            try
            {
                m_Items.insert(m_Items.begin() + Index, Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Types::Hold(Value);
            m_Version++;
            return S_OK;
        }

        HRESULT
        Remove(
            _In_ UINT32 Index) noexcept
        {
            if (Index >= m_Items.size())
                return E_BOUNDS;
            Types::Drop(m_Items[Index]);
            m_Items.erase(m_Items.begin() + Index);
            m_Version++;
            return S_OK;
        }

        std::mutex m_Lock;
        std::vector<Element> m_Items;
        UINT32 m_Version = 0;
    };

    template <class Types>
    class ListIterator final : public rt::Object<ListIterator<Types>, typename Types::Iterator>
    {
    public:
        using Element = typename Types::Element;

        static const wchar_t *ClassName() { return Types::IteratorName(); }

        ListIterator(
            _In_ IUnknown *Owner,
            _In_ ListState<Types> *State) noexcept : m_Owner(Owner), m_State(State), m_Version(State->Version())
        {
        }

        STDMETHODIMP
        get_Current(
            Element *Current) override
        {
            return m_State->GetAt(&m_Version, m_Position, Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            UINT32 Count;

            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;
            HRESULT Status = m_State->Size(&m_Version, &Count);
            if (SUCCEEDED(Status))
                *HasCurrent = m_Position < Count;
            return Status;
        }

        STDMETHODIMP
        MoveNext(
            boolean *HasCurrent) override
        {
            UINT32 Count;

            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = FALSE;
            HRESULT Status = m_State->Size(&m_Version, &Count);
            if (FAILED(Status))
                return Status;
            if (m_Position < Count)
                m_Position++;
            *HasCurrent = m_Position < Count;
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            Element *Items,
            UINT32 *Actual) override
        {
            HRESULT Status = m_State->GetMany(&m_Version, m_Position, Capacity, Items, Actual);
            if (SUCCEEDED(Status))
                m_Position += *Actual;
            return Status;
        }

    private:
        rt::ComPtr<IUnknown> m_Owner;
        ListState<Types> *m_State;
        UINT32 m_Version;
        UINT32 m_Position = 0;
    };

    template <class Types>
    HRESULT
    MakeIterator(
        _In_ IUnknown *Owner,
        _In_ ListState<Types> *State,
        _Outptr_ typename Types::Iterator **Iterator) noexcept
    {
        return rt::MakeAs<typename Types::Iterator>(new (std::nothrow) ListIterator<Types>(Owner, State), Iterator);
    }

    template <class Types>
    class ListView final : public rt::Object<ListView<Types>, typename Types::View, typename Types::Iterable>
    {
    public:
        using Element = typename Types::Element;

        static const wchar_t *ClassName() { return Types::ViewName(); }

        ListView(
            _In_ IUnknown *Owner,
            _In_ ListState<Types> *State) noexcept : m_Owner(Owner), m_State(State), m_Version(State->Version())
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            Element *Item) override
        {
            return m_State->GetAt(&m_Version, Index, Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            return m_State->Size(&m_Version, Size);
        }

        STDMETHODIMP
        IndexOf(
            Element Item,
            UINT32 *Index,
            boolean *Found) override
        {
            return m_State->IndexOf(&m_Version, Item, Index, Found);
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            Element *Items,
            UINT32 *Actual) override
        {
            return m_State->GetMany(&m_Version, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        First(
            typename Types::Iterator **Iterator) override
        {
            return MakeIterator<Types>(m_Owner.Get(), m_State, Iterator);
        }

    private:
        rt::ComPtr<IUnknown> m_Owner;
        ListState<Types> *m_State;
        UINT32 m_Version;
    };

    /* A list; Derived hears about every change through Changed */
    template <class Derived, class Types, class... Extra>
    class ListObject : public rt::Object<Derived, typename Types::Vector, typename Types::Iterable, Extra...>
    {
    public:
        using Element = typename Types::Element;

        static const wchar_t *ClassName() { return Types::VectorName(); }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            Element *Item) override
        {
            return m_State.GetAt(nullptr, Index, Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            return m_State.Size(nullptr, Size);
        }

        STDMETHODIMP
        GetView(
            typename Types::View **View) override
        {
            return rt::MakeAs<typename Types::View>(new (std::nothrow) ListView<Types>(this->Identity(), &m_State), View);
        }

        STDMETHODIMP
        IndexOf(
            Element Item,
            UINT32 *Index,
            boolean *Found) override
        {
            return m_State.IndexOf(nullptr, Item, Index, Found);
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            Element Item) override
        {
            HRESULT Status = m_State.SetAt(Index, Item);
            if (SUCCEEDED(Status))
                Changed(wfc::CollectionChange_ItemChanged, Index);
            return Status;
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            Element Item) override
        {
            HRESULT Status = m_State.InsertAt(Index, Item);
            if (SUCCEEDED(Status))
                Changed(wfc::CollectionChange_ItemInserted, Index);
            return Status;
        }

        STDMETHODIMP
        RemoveAt(
            UINT32 Index) override
        {
            HRESULT Status = m_State.RemoveAt(Index);
            if (SUCCEEDED(Status))
                Changed(wfc::CollectionChange_ItemRemoved, Index);
            return Status;
        }

        STDMETHODIMP
        Append(
            Element Item) override
        {
            UINT32 Index = 0;
            HRESULT Status = m_State.Append(Item, &Index);
            if (SUCCEEDED(Status))
                Changed(wfc::CollectionChange_ItemInserted, Index);
            return Status;
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            UINT32 Index = 0;
            HRESULT Status = m_State.RemoveAtEnd(&Index);
            if (SUCCEEDED(Status))
                Changed(wfc::CollectionChange_ItemRemoved, Index);
            return Status;
        }

        STDMETHODIMP
        Clear() override
        {
            m_State.Clear();
            Changed(wfc::CollectionChange_Reset, 0);
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            Element *Items,
            UINT32 *Actual) override
        {
            return m_State.GetMany(nullptr, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            Element *Items) override
        {
            HRESULT Status = m_State.ReplaceAll(Count, Items);
            if (SUCCEEDED(Status))
                Changed(wfc::CollectionChange_Reset, 0);
            return Status;
        }

        STDMETHODIMP
        First(
            typename Types::Iterator **Iterator) override
        {
            return MakeIterator<Types>(this->Identity(), &m_State, Iterator);
        }

    private:
        void
        Changed(
            _In_ wfc::CollectionChange Change,
            _In_ UINT32 Index) noexcept
        {
            if constexpr (requires(Derived &Self) { Self.Notify(Change, Index); })
                static_cast<Derived *>(this)->Notify(Change, Index);
        }

        ListState<Types> m_State;
    };

    class VectorChangedArgs final : public rt::Object<VectorChangedArgs, IVectorChangedEventArgs>
    {
    public:
        static constexpr bool WeakReferences = false;
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorChangedEventArgs"; }

        VectorChangedArgs(
            _In_ wfc::CollectionChange Change,
            _In_ UINT32 Index) noexcept : m_Change(Change), m_Index(Index)
        {
        }

        STDMETHODIMP
        get_CollectionChange(
            wfc::CollectionChange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Change;
            return S_OK;
        }

        STDMETHODIMP
        get_Index(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index;
            return S_OK;
        }

    private:
        wfc::CollectionChange m_Change;
        UINT32 m_Index;
    };

    class MenuItemList final : public ListObject<MenuItemList, MenuItemListTypes, IMenuItemObservableVector>
    {
    public:
        STDMETHODIMP
        add_VectorChanged(
            IMenuItemVectorChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_VectorChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_VectorChanged(
            EventRegistrationToken Token) override
        {
            return m_VectorChanged.Remove(Token);
        }

        void
        Notify(
            _In_ wfc::CollectionChange Change,
            _In_ UINT32 Index) noexcept
        {
            rt::ComPtr<VectorChangedArgs> Args = rt::Make<VectorChangedArgs>(Change, Index);
            if (Args)
                m_VectorChanged.Invoke(static_cast<IMenuItemObservableVector *>(this), static_cast<IVectorChangedEventArgs *>(Args.Get()));
        }

    private:
        rt::EventSource<IMenuItemVectorChangedHandler> m_VectorChanged;
    };

    class KindList final : public ListObject<KindList, KindListTypes>
    {
    };

    class RadialMenuItem final : public rt::Object<RadialMenuItem, IRadialControllerMenuItem, rt::Cloaked<IMenuItemInternal>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerMenuItem"; }

        HRESULT
        InitializeIcon(
            _In_opt_ HSTRING DisplayText,
            _In_ IInspectable *Icon) noexcept
        {
            std::unique_lock Guard(m_Lock);
            m_Icon = Icon;
            return m_DisplayText.Duplicate(DisplayText);
        }

        HRESULT
        InitializeKnownIcon(
            _In_opt_ HSTRING DisplayText,
            _In_ INT32 Icon) noexcept
        {
            std::unique_lock Guard(m_Lock);
            m_KnownIcon = Icon;
            return m_DisplayText.Duplicate(DisplayText);
        }

        HRESULT
        InitializeGlyph(
            _In_opt_ HSTRING DisplayText,
            _In_ HSTRING Glyph,
            _In_ HSTRING FontFamily,
            _In_opt_ wf::IUriRuntimeClass *FontUri) noexcept
        {
            std::unique_lock Guard(m_Lock);
            HRESULT Status = m_DisplayText.Duplicate(DisplayText);
            if (SUCCEEDED(Status))
                Status = m_Glyph.Duplicate(Glyph);
            if (SUCCEEDED(Status))
                Status = m_FontFamily.Duplicate(FontFamily);
            if (SUCCEEDED(Status) && FontUri)
                m_FontUri = FontUri;
            return Status;
        }

        STDMETHODIMP
        get_DisplayText(
            HSTRING *Value) override
        {
            std::shared_lock Guard(m_Lock);
            return m_DisplayText.CopyTo(Value);
        }

        STDMETHODIMP
        get_Tag(
            IInspectable **Value) override
        {
            std::shared_lock Guard(m_Lock);
            return m_Tag.CopyTo(Value);
        }

        STDMETHODIMP
        put_Tag(
            IInspectable *Value) override
        {
            std::unique_lock Guard(m_Lock);
            m_Tag = Value;
            return S_OK;
        }

        STDMETHODIMP
        add_Invoked(
            IMenuItemInvokedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            if (!Handler)
                return E_INVALIDARG;
            return m_Invoked.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Invoked(
            EventRegistrationToken Token) override
        {
            return m_Invoked.Remove(Token);
        }

        STDMETHODIMP
        get_InternalId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::shared_lock Guard(m_Lock);
            *Value = m_InternalId;
            return S_OK;
        }

        STDMETHODIMP
        put_InternalId(
            UINT32 Value) override
        {
            std::unique_lock Guard(m_Lock);
            m_InternalId = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_KnownIcon(
            INT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::shared_lock Guard(m_Lock);
            *Value = m_KnownIcon;
            return S_OK;
        }

        STDMETHODIMP
        get_Icon(
            IInspectable **Value) override
        {
            std::shared_lock Guard(m_Lock);
            return m_Icon.CopyTo(Value);
        }

        STDMETHODIMP
        get_Glyph(
            HSTRING *Value) override
        {
            std::shared_lock Guard(m_Lock);
            return m_Glyph.CopyTo(Value);
        }

        STDMETHODIMP
        get_FontFamily(
            HSTRING *Value) override
        {
            std::shared_lock Guard(m_Lock);
            return m_FontFamily.CopyTo(Value);
        }

        STDMETHODIMP
        get_FontFileUri(
            wf::IUriRuntimeClass **Value) override
        {
            std::shared_lock Guard(m_Lock);
            return m_FontUri.CopyTo(Value);
        }

        /* Invoked carries no arguments */
        STDMETHODIMP
        Invoke() override
        {
            m_Invoked.Invoke(static_cast<IRadialControllerMenuItem *>(this), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

    private:
        std::shared_mutex m_Lock;
        rt::String m_DisplayText;
        rt::String m_Glyph;
        rt::String m_FontFamily;
        INT32 m_KnownIcon = 0;
        rt::ComPtr<IInspectable> m_Icon;
        rt::ComPtr<wf::IUriRuntimeClass> m_FontUri;
        rt::ComPtr<IInspectable> m_Tag;
        UINT32 m_InternalId = 0;
        rt::EventSource<IMenuItemInvokedHandler> m_Invoked;
    };

    template <class Init>
    HRESULT
    MakeMenuItem(
        _In_ Init &&Initialize,
        _Outptr_ IRadialControllerMenuItem **Result) noexcept
    {
        rt::ComPtr<RadialMenuItem> Item = rt::Make<RadialMenuItem>();
        if (!Item)
            return E_OUTOFMEMORY;
        HRESULT Status = Initialize(Item.Get());
        if (FAILED(Status))
            return Status;
        *Result = Item.Detach();
        return S_OK;
    }

    class RadialMenuItemStatics final
        : public rt::ActivationFactory<RadialMenuItemStatics, IRadialControllerMenuItemStatics, IRadialControllerMenuItemStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerMenuItem"; }

        STDMETHODIMP
        CreateFromIcon(
            HSTRING DisplayText,
            IInspectable *Icon,
            IRadialControllerMenuItem **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!Icon || !IsTextUsable(DisplayText))
                return RejectItem(E_INVALIDARG);
            return MakeMenuItem([&](RadialMenuItem *Item) { return Item->InitializeIcon(DisplayText, Icon); }, Result);
        }

        STDMETHODIMP
        CreateFromKnownIcon(
            HSTRING DisplayText,
            INT32 Icon,
            IRadialControllerMenuItem **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!IsTextUsable(DisplayText))
                return RejectItem(E_INVALIDARG);
            return MakeMenuItem([&](RadialMenuItem *Item) { return Item->InitializeKnownIcon(DisplayText, Icon); }, Result);
        }

        STDMETHODIMP
        CreateFromFontGlyph(
            HSTRING DisplayText,
            HSTRING Glyph,
            HSTRING FontFamily,
            IRadialControllerMenuItem **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!IsTextUsable(DisplayText) || !IsGlyphUsable(Glyph, FontFamily))
                return RejectItem(E_INVALIDARG);
            return MakeMenuItem([&](RadialMenuItem *Item) { return Item->InitializeGlyph(DisplayText, Glyph, FontFamily, nullptr); }, Result);
        }

        STDMETHODIMP
        CreateFromFontGlyphWithUri(
            HSTRING DisplayText,
            HSTRING Glyph,
            HSTRING FontFamily,
            wf::IUriRuntimeClass *FontUri,
            IRadialControllerMenuItem **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!IsTextUsable(DisplayText) || !IsGlyphUsable(Glyph, FontFamily) || !FontUri)
                return RejectItem(E_INVALIDARG);
            if (FAILED(CheckFontUri(FontUri)))
                return RejectItem(E_INVALIDARG);
            return MakeMenuItem([&](RadialMenuItem *Item) { return Item->InitializeGlyph(DisplayText, Glyph, FontFamily, FontUri); }, Result);
        }
    };

    /*
     * The menu of one controller. Items go to the shell as the application adds them; without the shell's
     * radial menu service the menu still works as a list and selection queries answer nothing selected.
     */
    class RadialMenu final : public rt::Object<RadialMenu, IRadialControllerMenu, rt::Cloaked<IRadialMenuPrivate>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerMenu"; }

        ~RadialMenu()
        {
            std::shared_lock Guard(m_Lock);
            if (m_Broker)
                m_Broker->Unregister(m_Window, m_MenuId, m_Cookie);
            if (m_Items)
                m_Items->remove_VectorChanged(m_ItemsToken);
        }

        HRESULT
        Initialize(
            _In_ UINT64 InputSink,
            _In_ HWND Window) noexcept
        {
            std::unique_lock Guard(m_Lock);

            m_InputSink = InputSink;
            m_Window = Window;

            m_Items = rt::Make<MenuItemList>();
            if (!m_Items)
                return E_OUTOFMEMORY;

            rt::ComPtr<IMenuItemVectorChangedHandler> ItemsChanged = AcMakeHandler<IMenuItemVectorChangedHandler>(
                [this](IMenuItemObservableVector *, IVectorChangedEventArgs *Args) -> HRESULT
                {
                    return OnItemsChanged(Args);
                });
            if (!ItemsChanged)
                return E_OUTOFMEMORY;
            HRESULT Status = m_Items->add_VectorChanged(ItemsChanged.Get(), &m_ItemsToken);
            if (FAILED(Status))
                return Status;

            m_InvokedHandler = AcMakeHandler<IObjectEventHandler>(
                [this](IInspectable *, IInspectable *Args) -> HRESULT
                {
                    return OnItemInvoked(Args);
                });
            if (!m_InvokedHandler)
                return E_OUTOFMEMORY;

            /* No shell service leaves the menu working locally */
            GetRadialBroker(m_Broker);
            if (m_Broker)
                m_Broker->Register(m_Window, m_InputSink, m_InvokedHandler.Get(), &m_MenuId, &m_Cookie);
            return S_OK;
        }

        STDMETHODIMP
        get_Items(
            IMenuItemVector **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::shared_lock Guard(m_Lock);
            return m_Items->QueryInterface(__uuidof(IMenuItemVector), reinterpret_cast<void **>(Value));
        }

        /* The menu reads as enabled whatever was set */
        STDMETHODIMP
        get_IsEnabled(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        put_IsEnabled(
            boolean Value) override
        {
            std::unique_lock Guard(m_Lock);
            m_Enabled = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        GetSelectedMenuItem(
            IRadialControllerMenuItem **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            std::shared_lock Guard(m_Lock);
            if (!m_Broker)
                return S_OK;

            UINT32 MenuId = 0;
            m_Broker->GetSelectedItem(m_Window, &MenuId, &m_SelectedId);
            if (MenuId != m_MenuId)
                return S_OK;

            rt::ComPtr<IRadialControllerMenuItem> Item;
            rt::ComPtr<IMenuItemInternal> Internal;
            HRESULT Status = FindItem(m_SelectedId, Item, Internal);
            if (FAILED(Status))
                return Status;
            *Result = Item.Detach();
            return S_OK;
        }

        STDMETHODIMP
        SelectMenuItem(
            IRadialControllerMenuItem *MenuItem) override
        {
            rt::ComPtr<IMenuItemInternal> Internal;

            if (!MenuItem)
                return E_INVALIDARG;

            std::shared_lock Guard(m_Lock);
            HRESULT Status = MenuItem->QueryInterface(__uuidof(IMenuItemInternal), Internal.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = Internal->get_InternalId(&m_SelectedId);
            if (FAILED(Status))
                return Status;

            boolean Selected = FALSE;
            if (m_Broker)
                m_Broker->SelectItem(m_Window, m_MenuId, m_SelectedId, &Selected);
            return S_OK;
        }

        STDMETHODIMP
        TrySelectPreviouslySelectedMenuItem(
            boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = FALSE;

            std::shared_lock Guard(m_Lock);
            if (m_Broker)
                m_Broker->TrySelectPreviousItem(m_Window, Result);
            return S_OK;
        }

        STDMETHODIMP
        get_Window(
            UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = reinterpret_cast<UINT_PTR>(m_Window);
            return S_OK;
        }

    private:
        /* Finds the item the shell knows by Id, or leaves Item empty */
        HRESULT
        FindItem(
            _In_ UINT32 Id,
            _Out_ rt::ComPtr<IRadialControllerMenuItem> &Item,
            _Out_ rt::ComPtr<IMenuItemInternal> &Internal) noexcept
        {
            UINT32 Count = 0;

            Item.Reset();
            Internal.Reset();
            HRESULT Status = m_Items->get_Size(&Count);
            if (FAILED(Status))
                return Status;

            for (UINT32 Index = 0; Index < Count; Index++)
            {
                rt::ComPtr<IRadialControllerMenuItem> Candidate;
                rt::ComPtr<IMenuItemInternal> Details;
                UINT32 CandidateId = 0;

                m_Items->GetAt(Index, Candidate.Put());
                if (!Candidate)
                    return E_POINTER;
                Status = Candidate->QueryInterface(__uuidof(IMenuItemInternal), Details.PutVoid());
                if (FAILED(Status))
                    return Status;
                Status = Details->get_InternalId(&CandidateId);
                if (FAILED(Status))
                    return Status;
                if (CandidateId == Id)
                {
                    Item = std::move(Candidate);
                    Internal = std::move(Details);
                    break;
                }
            }
            return S_OK;
        }

        /* Mirrors the change to the shell; m_Sent keeps what it was told so removals can name the item */
        HRESULT
        OnItemsChanged(
            _In_ IVectorChangedEventArgs *Args) noexcept
        {
            wfc::CollectionChange Change = wfc::CollectionChange_Reset;
            UINT32 Index = 0;

            HRESULT Status = Args->get_CollectionChange(&Change);
            if (FAILED(Status))
                return Status;

            std::unique_lock Guard(m_Lock);
            switch (Change)
            {
                case wfc::CollectionChange_Reset:
                {
                    if (m_Broker)
                        m_Broker->ClearItems(m_Window, m_MenuId);
                    m_Sent.clear();
                    return S_OK;
                }

                case wfc::CollectionChange_ItemInserted:
                {
                    rt::ComPtr<IRadialControllerMenuItem> Item;
                    rt::ComPtr<IMenuItemInternal> Internal;

                    Status = Args->get_Index(&Index);
                    if (SUCCEEDED(Status))
                        Status = m_Items->GetAt(Index, Item.Put());
                    if (FAILED(Status))
                        return Status;
                    if (Index > m_Sent.size())
                        return E_BOUNDS;
                    try
                    {
                        m_Sent.insert(m_Sent.begin() + Index, Item);
                    }
                    catch (...)
                    {
                        return E_OUTOFMEMORY;
                    }

                    Status = Item->QueryInterface(__uuidof(IMenuItemInternal), Internal.PutVoid());
                    if (FAILED(Status))
                        return Status;
                    Status = Internal->put_InternalId(++m_LastId);
                    if (FAILED(Status))
                        return Status;
                    SendAddedItem(Item.Get(), Index);
                    return S_OK;
                }

                case wfc::CollectionChange_ItemRemoved:
                {
                    rt::ComPtr<IMenuItemInternal> Internal;
                    UINT32 Id = 0;

                    Status = Args->get_Index(&Index);
                    if (FAILED(Status))
                        return Status;
                    if (Index >= m_Sent.size())
                        return E_BOUNDS;
                    rt::ComPtr<IRadialControllerMenuItem> Item = m_Sent[Index];
                    m_Sent.erase(m_Sent.begin() + Index);

                    if (!Item)
                        return E_POINTER;
                    Status = Item->QueryInterface(__uuidof(IMenuItemInternal), Internal.PutVoid());
                    if (SUCCEEDED(Status))
                        Status = Internal->get_InternalId(&Id);
                    if (FAILED(Status))
                        return Status;
                    if (m_Broker)
                        m_Broker->RemoveItem(m_Window, m_MenuId, Id);
                    return S_OK;
                }

                default:
                    return S_OK;
            }
        }

        /* A font glyph wins when both glyph and family are set, then a custom icon, then the known icon */
        HRESULT
        SendAddedItem(
            _In_ IRadialControllerMenuItem *Item,
            _In_ UINT32 Index) noexcept
        {
            rt::ComPtr<IMenuItemInternal> Internal;
            rt::ComPtr<IInspectable> Icon;
            rt::String Text;
            UINT32 Id = 0;

            HRESULT Status = Item->QueryInterface(__uuidof(IMenuItemInternal), Internal.PutVoid());
            if (SUCCEEDED(Status))
                Status = Internal->get_InternalId(&Id);
            if (SUCCEEDED(Status))
                Status = Item->get_DisplayText(Text.Put());
            if (SUCCEEDED(Status))
                Status = Internal->get_Icon(Icon.Put());
            if (FAILED(Status))
                return Status;
            if (!m_Broker)
                return S_OK;

            rt::String Glyph;
            rt::String FontFamily;
            Status = Internal->get_Glyph(Glyph.Put());
            if (SUCCEEDED(Status))
                Status = Internal->get_FontFamily(FontFamily.Put());
            if (FAILED(Status))
                return Status;

            if (!Glyph.Empty() && !FontFamily.Empty())
            {
                rt::ComPtr<wf::IUriRuntimeClass> FontUri;
                Status = Internal->get_FontFileUri(FontUri.Put());
                if (FAILED(Status))
                    return Status;
                m_Broker->AddFontGlyphItem(m_Window, m_MenuId, Index, Text.Get(), Id, Glyph.Get(), FontFamily.Get(), FontUri.Get());
                return S_OK;
            }

            if (Icon)
            {
                m_Broker->AddIconItem(m_Window, m_MenuId, Index, Text.Get(), Id, Icon.Get());
                return S_OK;
            }

            INT32 KnownIcon = 0;
            Status = Internal->get_KnownIcon(&KnownIcon);
            if (FAILED(Status))
                return Status;
            m_Broker->AddKnownIconItem(m_Window, m_MenuId, Index, Text.Get(), Id, KnownIcon);
            return S_OK;
        }

        /* The shell reports a pick: select the item, raise its Invoked, then tell the shell it was handled */
        HRESULT
        OnItemInvoked(
            _In_opt_ IInspectable *Args) noexcept
        {
            rt::ComPtr<IMenuInvokedArgs> Invoked;
            UINT32 Id = 0;

            if (!Args)
                return E_POINTER;
            HRESULT Status = Args->QueryInterface(__uuidof(IMenuInvokedArgs), Invoked.PutVoid());
            if (FAILED(Status))
                return Status;
            Invoked->get_ItemId(&Id);

            rt::ComPtr<IRadialControllerMenuItem> Item;
            rt::ComPtr<IMenuItemInternal> Internal;
            Status = FindItem(Id, Item, Internal);
            if (FAILED(Status))
                return Status;
            if (Internal)
            {
                m_SelectedId = Id;
                Status = Internal->Invoke();
                if (FAILED(Status))
                    return Status;
            }

            if (m_Broker)
                m_Broker->ItemInvoked(m_InputSink);
            return S_OK;
        }

        std::shared_mutex m_Lock;
        rt::ComPtr<MenuItemList> m_Items;
        std::vector<rt::ComPtr<IRadialControllerMenuItem>> m_Sent;
        rt::ComPtr<IObjectEventHandler> m_InvokedHandler;
        rt::ComPtr<IRadialMenuBroker> m_Broker;
        EventRegistrationToken m_ItemsToken{};
        UINT64 m_InputSink = 0;
        HWND m_Window = nullptr;
        UINT64 m_Cookie = 0;
        UINT32 m_MenuId = 0;
        UINT32 m_SelectedId = 0;
        UINT32 m_LastId = 0;
        bool m_Enabled = true;
    };

    /* Registered as Windows.UI.Input.RadialControllerMenu; the menu itself is only made for a controller */
    class RadialMenuFactory final : public rt::ActivationFactory<RadialMenuFactory, IRadialMenuFactoryPrivate>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerMenu"; }

        STDMETHODIMP
        CreateForController(
            UINT64 InputSink,
            HWND Window,
            IRadialControllerMenu **Menu) override
        {
            if (!Menu)
                return E_POINTER;
            *Menu = nullptr;

            rt::ComPtr<RadialMenu> Created = rt::Make<RadialMenu>();
            if (!Created)
                return E_OUTOFMEMORY;
            HRESULT Status = Created->Initialize(InputSink, Window);
            if (FAILED(Status))
                return Status;

            SetPropW(Window, L"IsRadialControllerMenuCreated", reinterpret_cast<HANDLE>(1));
            *Menu = Created.Detach();
            return S_OK;
        }
    };

    /* One per window, kept as a window service */
    class RadialConfiguration final
        : public rt::Object<RadialConfiguration, IRadialControllerConfiguration, IRadialControllerConfiguration2, rt::Cloaked<IRadialConfigurationInternal>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerConfiguration"; }

        explicit RadialConfiguration(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
            GetRadialBroker(m_Broker);
        }

        STDMETHODIMP
        SetDefaultMenuItems(
            IKindIterable *Buttons) override
        {
            std::scoped_lock Guard(m_Lock);

            m_DefaultsUntouched = false;
            if (Buttons)
            {
                HRESULT Status = Buttons->QueryInterface(__uuidof(IKindIterable), m_Defaults.PutVoid());
                if (FAILED(Status))
                    return Status;
            }
            else
            {
                /* No list means none of the system items */
                m_EmptyDefaults = rt::Make<KindList>();
                if (!m_EmptyDefaults)
                    return E_OUTOFMEMORY;
                HRESULT Status = m_EmptyDefaults->QueryInterface(__uuidof(IKindIterable), m_Defaults.PutVoid());
                if (FAILED(Status))
                    return Status;
            }

            if (m_Broker)
            {
                CallTimeout Timeout;
                m_Broker->SetDefaultItems(m_Window, m_Defaults.Get());
            }
            return S_OK;
        }

        STDMETHODIMP
        ResetToDefaultMenuItems() override
        {
            std::scoped_lock Guard(m_Lock);
            if (m_Broker)
                m_Broker->ResetDefaultItems(m_Window);
            return S_OK;
        }

        STDMETHODIMP
        TrySelectDefaultMenuItem(
            INT32 Type,
            boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = FALSE;

            std::scoped_lock Guard(m_Lock);
            if (m_Broker)
                m_Broker->TrySelectDefaultItem(m_Window, Type, Result);
            return S_OK;
        }

        STDMETHODIMP
        put_ActiveControllerWhenMenuIsSuppressed(
            IRadialController *Value) override
        {
            std::scoped_lock Guard(m_Lock);
            m_ActiveController = Value;
            return SuppressionChanged();
        }

        STDMETHODIMP
        get_ActiveControllerWhenMenuIsSuppressed(
            IRadialController **Value) override
        {
            std::scoped_lock Guard(m_Lock);
            return m_ActiveController.CopyTo(Value);
        }

        STDMETHODIMP
        put_IsMenuSuppressed(
            boolean Value) override
        {
            std::scoped_lock Guard(m_Lock);
            m_WasSuppressed = m_Suppressed;
            m_Suppressed = Value != FALSE;
            return SuppressionChanged();
        }

        STDMETHODIMP
        get_IsMenuSuppressed(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            *Value = m_Suppressed;
            return S_OK;
        }

        /* After the shell restarts it has to hear the suppression and default items again */
        STDMETHODIMP
        RefreshConnectionToShell() override
        {
            std::scoped_lock Guard(m_Lock);

            GetRadialBroker(m_Broker);
            if (!m_Broker)
                return S_OK;
            if (m_Suppressed)
                SuppressionChanged();
            if (!m_DefaultsUntouched)
                m_Broker->SetDefaultItems(m_Window, m_Defaults.Get());
            return S_OK;
        }

    private:
        /* Only a change into or out of suppression reaches the shell */
        HRESULT
        SuppressionChanged() noexcept
        {
            if ((!m_Suppressed && !m_WasSuppressed) || !m_Broker)
                return S_OK;

            if (m_ActiveController)
            {
                rt::ComPtr<IRadialInputSink> Sink;
                UINT64 InputSink = 0;
                HRESULT Status = m_ActiveController->QueryInterface(__uuidof(IRadialInputSink), Sink.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Sink->get_InputSink(&InputSink);
                if (FAILED(Status))
                    return Status;
            }
            m_Broker->SetMenuSuppressed(m_Window, m_Suppressed);
            return S_OK;
        }

        std::mutex m_Lock;
        HWND m_Window;
        rt::ComPtr<IRadialMenuBroker> m_Broker;
        bool m_DefaultsUntouched = true;
        rt::ComPtr<IKindIterable> m_Defaults;
        rt::ComPtr<KindList> m_EmptyDefaults;
        bool m_WasSuppressed = false;
        bool m_Suppressed = false;
        rt::ComPtr<IRadialController> m_ActiveController;
    };

    HRESULT
    EnsureConfiguration(
        _In_ HWND Window,
        _In_ REFIID Iid,
        _Outptr_ void **Object) noexcept
    {
        HRESULT Status = CoreQueryWindowService(Window, __uuidof(IRadialControllerConfiguration), Iid, Object);
        if (Status != REGDB_E_IIDNOTREG)
            return Status;

        rt::ComPtr<RadialConfiguration> Configuration = rt::Make<RadialConfiguration>(Window);
        if (!Configuration)
            return E_OUTOFMEMORY;
        Status = CoreRegisterWindowService(Window, __uuidof(IRadialControllerConfiguration),
                                           static_cast<IRadialControllerConfiguration *>(Configuration.Get()));
        if (Status == HRESULT_FROM_WIN32(ERROR_ALREADY_REGISTERED))
            return CoreQueryWindowService(Window, __uuidof(IRadialControllerConfiguration), Iid, Object);
        if (FAILED(Status))
            return Status;
        return Configuration->QueryInterface(Iid, Object);
    }

    class RadialConfigurationStatics final
        : public rt::ActivationFactory<RadialConfigurationStatics, IRadialControllerConfigurationStatics, IRadialControllerConfigurationStatics2,
                                       rt::Cloaked<IRadialControllerConfigurationInterop>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerConfiguration"; }

        STDMETHODIMP
        GetForCurrentView(
            IRadialControllerConfiguration **Configuration) override
        {
            rt::ComPtr<wuc::ICoreWindow> CoreWindow;
            HWND Window = nullptr;

            if (!Configuration)
                return E_POINTER;
            *Configuration = nullptr;
            HRESULT Status = AcCurrentCoreWindow(CoreWindow, &Window);
            if (FAILED(Status))
                return Status;
            return EnsureConfiguration(Window, __uuidof(IRadialControllerConfiguration), reinterpret_cast<void **>(Configuration));
        }

        STDMETHODIMP
        GetForWindow(
            HWND Window,
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            return EnsureConfiguration(Window, Iid, Object);
        }

        STDMETHODIMP
        put_AppController(
            IRadialController *Value) override
        {
            std::unique_lock Guard(m_Lock);
            m_AppController = Value;
            return AppControllerChanged();
        }

        STDMETHODIMP
        get_AppController(
            IRadialController **Value) override
        {
            std::shared_lock Guard(m_Lock);
            return m_AppController.CopyTo(Value);
        }

        STDMETHODIMP
        put_IsAppControllerEnabled(
            boolean Value) override
        {
            std::unique_lock Guard(m_Lock);
            m_WasEnabled = m_Enabled;
            m_Enabled = Value != FALSE;
            return AppControllerChanged();
        }

        STDMETHODIMP
        get_IsAppControllerEnabled(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::shared_lock Guard(m_Lock);
            *Value = m_Enabled;
            return S_OK;
        }

    private:
        /* The shell learns which window's menu the process-wide controller drives */
        HRESULT
        AppControllerChanged() noexcept
        {
            if (!m_Enabled && !m_WasEnabled)
                return S_OK;

            GetRadialBroker(m_Broker);
            if (!m_Broker)
                return S_OK;

            if (m_AppController)
            {
                rt::ComPtr<IRadialInputSink> Sink;
                rt::ComPtr<IRadialControllerMenu> Menu;
                rt::ComPtr<IRadialMenuPrivate> MenuWindow;
                UINT64 InputSink = 0;

                HRESULT Status = m_AppController->QueryInterface(__uuidof(IRadialInputSink), Sink.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Sink->get_InputSink(&InputSink);
                if (SUCCEEDED(Status))
                    Status = m_AppController->get_Menu(Menu.Put());
                if (SUCCEEDED(Status))
                    Status = Menu->QueryInterface(__uuidof(IRadialMenuPrivate), MenuWindow.PutVoid());
                if (SUCCEEDED(Status))
                    Status = MenuWindow->get_Window(&m_MenuWindow);
                if (FAILED(Status))
                    return Status;
            }

            if (m_MenuWindow)
                m_Broker->SetAppControllerEnabled(reinterpret_cast<HWND>(static_cast<UINT_PTR>(m_MenuWindow)), m_Enabled);
            return S_OK;
        }

        std::shared_mutex m_Lock;
        bool m_WasEnabled = false;
        bool m_Enabled = false;
        rt::ComPtr<IRadialController> m_AppController;
        rt::ComPtr<IRadialMenuBroker> m_Broker;
        UINT64 m_MenuWindow = 0;
    };
}

HRESULT
AcCreateRadialMenuFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::MakeAs<IActivationFactory>(new (std::nothrow) RadialMenuFactory(), Factory);
}

HRESULT
AcCreateRadialMenuItemFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::MakeAs<IActivationFactory>(new (std::nothrow) RadialMenuItemStatics(), Factory);
}

HRESULT
AcCreateRadialConfigurationFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::MakeAs<IActivationFactory>(new (std::nothrow) RadialConfigurationStatics(), Factory);
}
