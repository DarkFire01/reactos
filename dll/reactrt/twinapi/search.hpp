/*
 * PROJECT:     ReactOS Shell Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Interfaces of the search suggestion classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "twinapi.hpp"
#include <ocidl.h>
#include <servprov.h>

/*
 * Hand-written from the Windows SDK: same IIDs, method order and parameters. Runtime class parameters
 * are passed as their default interface.
 */
namespace srch
{
    struct ISearchSuggestionManager;
    struct ISearchSuggestionsRequest;
    struct ISuggestionObservableVector;
    struct IObjectObservableVector;
    struct IBindableObservableVector;
    struct IThreadPoolTimer;

    enum CollectionChange : INT32
    {
        CollectionChangeReset = 0,
        CollectionChangeItemInserted = 1,
        CollectionChangeItemRemoved = 2,
        CollectionChangeItemChanged = 3
    };

    struct __declspec(uuid("30d5a829-7fa4-4026-83bb-d75bae4ea99e")) __declspec(novtable) IClosable : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    };

    struct __declspec(uuid("575933df-34fe-4480-af15-07691f3d5d9b")) __declspec(novtable) IVectorChangedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CollectionChange(CollectionChange *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Index(UINT32 *Value) = 0;
    };

    /* IIterator<String> */
    struct __declspec(uuid("8c304ebb-6615-50a4-8829-879ecd443236")) __declspec(novtable) IStringIterator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Current(HSTRING *Current) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE MoveNext(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Capacity, HSTRING *Items, UINT32 *Actual) = 0;
    };

    /* IIterable<String> */
    struct __declspec(uuid("e2fcc7c1-3bfc-5a0b-b2b0-72e769d1cb7e")) __declspec(novtable) IStringIterable : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE First(IStringIterator **Iterator) = 0;
    };

    /* IVectorView<String> */
    struct __declspec(uuid("2f13c006-a03a-5f69-b090-75a43e33423e")) __declspec(novtable) IStringVectorView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, HSTRING *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(HSTRING Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, HSTRING *Items, UINT32 *Actual) = 0;
    };

    /* IVector<String> */
    struct __declspec(uuid("98b9acc1-4b56-532e-ac73-03d5291cca90")) __declspec(novtable) IStringVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, HSTRING *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetView(IStringVectorView **View) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(HSTRING Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAt(UINT32 Index, HSTRING Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE InsertAt(UINT32 Index, HSTRING Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAt(UINT32 Index) = 0;
        virtual HRESULT STDMETHODCALLTYPE Append(HSTRING Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAtEnd() = 0;
        virtual HRESULT STDMETHODCALLTYPE Clear() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, HSTRING *Items, UINT32 *Actual) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReplaceAll(UINT32 Count, HSTRING *Items) = 0;
    };

    enum SearchSuggestionKind : INT32
    {
        SearchSuggestionKindQuery = 0,
        SearchSuggestionKindResult = 1,
        SearchSuggestionKindSeparator = 2
    };

    /* Core.ISearchSuggestion */
    struct __declspec(uuid("5b5554b0-1527-437b-95c5-8d18d2b8af55")) __declspec(novtable) ISearchSuggestion : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Kind(SearchSuggestionKind *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Tag(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DetailText(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Image(IUnknown **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ImageAlternateText(HSTRING *Value) = 0;
    };

    /* IIterator<SearchSuggestion> */
    struct __declspec(uuid("c3157582-f72f-513a-b089-6208188ec2b6")) __declspec(novtable) ISuggestionIterator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Current(ISearchSuggestion **Current) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE MoveNext(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Capacity, ISearchSuggestion **Items, UINT32 *Actual) = 0;
    };

    /* IIterable<SearchSuggestion> */
    struct __declspec(uuid("df956160-f155-5816-b38b-a2ff0629ba0e")) __declspec(novtable) ISuggestionIterable : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE First(ISuggestionIterator **Iterator) = 0;
    };

    /* IVectorView<SearchSuggestion> */
    struct __declspec(uuid("05ac2ec0-f0c8-5cad-b4f9-f985e0f79fe9")) __declspec(novtable) ISuggestionVectorView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, ISearchSuggestion **Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(ISearchSuggestion *Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, ISearchSuggestion **Items, UINT32 *Actual) = 0;
    };

    /* IVector<SearchSuggestion> */
    struct __declspec(uuid("1cc36c46-19be-5d6b-a56d-047413252c69")) __declspec(novtable) ISuggestionVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, ISearchSuggestion **Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetView(ISuggestionVectorView **View) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(ISearchSuggestion *Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAt(UINT32 Index, ISearchSuggestion *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE InsertAt(UINT32 Index, ISearchSuggestion *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAt(UINT32 Index) = 0;
        virtual HRESULT STDMETHODCALLTYPE Append(ISearchSuggestion *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAtEnd() = 0;
        virtual HRESULT STDMETHODCALLTYPE Clear() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, ISearchSuggestion **Items, UINT32 *Actual) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReplaceAll(UINT32 Count, ISearchSuggestion **Items) = 0;
    };

    /* VectorChangedEventHandler<SearchSuggestion> */
    struct __declspec(uuid("cb7b988b-468a-5eae-afe4-df8b005f80af")) __declspec(novtable) ISuggestionVectorChangedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ISuggestionObservableVector *Sender, IVectorChangedEventArgs *Args) = 0;
    };

    /* IObservableVector<SearchSuggestion> */
    struct __declspec(uuid("e885956c-72c1-514f-ad9a-2943b880ae13")) __declspec(novtable) ISuggestionObservableVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_VectorChanged(ISuggestionVectorChangedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_VectorChanged(EventRegistrationToken Token) = 0;
    };

    /* IIterator<Object> */
    struct __declspec(uuid("44a94f2d-04f8-5091-b336-be7892dd10be")) __declspec(novtable) IObjectIterator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Current(IInspectable **Current) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE MoveNext(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Capacity, IInspectable **Items, UINT32 *Actual) = 0;
    };

    /* IIterable<Object> */
    struct __declspec(uuid("092b849b-60b1-52be-a44a-6fe8e933cbe4")) __declspec(novtable) IObjectIterable : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE First(IObjectIterator **Iterator) = 0;
    };

    /* IVectorView<Object> */
    struct __declspec(uuid("a6487363-b074-5c60-ab16-866dce4ee54d")) __declspec(novtable) IObjectVectorView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, IInspectable **Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(IInspectable *Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, IInspectable **Items, UINT32 *Actual) = 0;
    };

    /* IVector<Object> */
    struct __declspec(uuid("b32bdca4-5e52-5b27-bc5d-d66a1a268c2a")) __declspec(novtable) IObjectVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, IInspectable **Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetView(IObjectVectorView **View) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(IInspectable *Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAt(UINT32 Index, IInspectable *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE InsertAt(UINT32 Index, IInspectable *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAt(UINT32 Index) = 0;
        virtual HRESULT STDMETHODCALLTYPE Append(IInspectable *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAtEnd() = 0;
        virtual HRESULT STDMETHODCALLTYPE Clear() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, IInspectable **Items, UINT32 *Actual) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReplaceAll(UINT32 Count, IInspectable **Items) = 0;
    };

    /* VectorChangedEventHandler<Object> */
    struct __declspec(uuid("b423a801-d35e-56b9-813b-00889536cb98")) __declspec(novtable) IObjectVectorChangedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IObjectObservableVector *Sender, IVectorChangedEventArgs *Args) = 0;
    };

    /* IObservableVector<Object> */
    struct __declspec(uuid("7b81c56a-0985-518d-baa9-0da9ae009f65")) __declspec(novtable) IObjectObservableVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_VectorChanged(IObjectVectorChangedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_VectorChanged(EventRegistrationToken Token) = 0;
    };

    /* Windows.UI.Xaml.Interop.BindableVectorChangedEventHandler */
    struct __declspec(uuid("624cd4e1-d007-43b1-9c03-af4d3e6258c4")) __declspec(novtable) IBindableVectorChangedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IBindableObservableVector *Vector, IInspectable *Args) = 0;
    };

    struct __declspec(uuid("fe1eb536-7e7f-4f90-ac9a-474984aae512")) __declspec(novtable) IBindableObservableVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_VectorChanged(IBindableVectorChangedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_VectorChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("eeaeb062-743d-456e-84a3-23f06f2d15d7")) __declspec(novtable) ILocalContentSuggestionSettings : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE put_Enabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Enabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Locations(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AqsFilter(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AqsFilter(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PropertiesToMatch(IStringVector **Value) = 0;
    };

    struct __declspec(uuid("46a1205b-69c9-4745-b72f-a8a4fc8f24ae")) __declspec(novtable) ISearchQueryLinguisticDetails : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_QueryTextAlternatives(IStringVectorView **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_QueryTextCompositionStart(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_QueryTextCompositionLength(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("cac6c3b8-3c64-4dfd-ad9f-479e4d4065a4")) __declspec(novtable) ISearchQueryLinguisticDetailsFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateInstance(IStringIterable *QueryTextAlternatives, UINT32 QueryTextCompositionStart,
                                                         UINT32 QueryTextCompositionLength, ISearchQueryLinguisticDetails **Value) = 0;
    };

    struct __declspec(uuid("82fb460e-0940-4b6d-b8d0-642b30989e15")) __declspec(novtable) ISearchPaneQueryLinguisticDetails : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_QueryTextAlternatives(IStringVectorView **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_QueryTextCompositionStart(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_QueryTextCompositionLength(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("323a8a4b-fbea-4446-abbc-3da7915fdd3a")) __declspec(novtable) ISearchSuggestionCollection : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AppendQuerySuggestion(HSTRING Text) = 0;
        virtual HRESULT STDMETHODCALLTYPE AppendQuerySuggestions(IStringIterable *Suggestions) = 0;
        virtual HRESULT STDMETHODCALLTYPE AppendResultSuggestion(HSTRING Text, HSTRING DetailText, HSTRING Tag, IUnknown *Image,
                                                                 HSTRING ImageAlternateText) = 0;
        virtual HRESULT STDMETHODCALLTYPE AppendSearchSeparator(HSTRING Label) = 0;
    };

    struct __declspec(uuid("b71598a9-c065-456d-a845-1eccec5dc28b")) __declspec(novtable) ISearchSuggestionsRequestDeferral : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Complete() = 0;
    };

    struct __declspec(uuid("4e4e26a7-44e5-4039-9099-6000ead1f0c6")) __declspec(novtable) ISearchSuggestionsRequest : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SearchSuggestionCollection(ISearchSuggestionCollection **Collection) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(ISearchSuggestionsRequestDeferral **Deferral) = 0;
    };

    /* Core.ISearchSuggestionsRequestedEventArgs */
    struct __declspec(uuid("6fd519e5-9e7e-4ab4-8be3-c76b1bd4344a")) __declspec(novtable) ISearchSuggestionsRequestedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_QueryText(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Language(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LinguisticDetails(ISearchQueryLinguisticDetails **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Request(ISearchSuggestionsRequest **Value) = 0;
    };

    /* Core.IRequestingFocusOnKeyboardInputEventArgs */
    struct __declspec(uuid("a1195f27-b1a7-41a2-879d-6a68687e5985")) __declspec(novtable) IRequestingFocusOnKeyboardInputEventArgs : IInspectable
    {
    };

    /* TypedEventHandler<SearchSuggestionManager, SearchSuggestionsRequestedEventArgs> */
    struct __declspec(uuid("7e7f3cdf-80d9-5646-8743-ec1e38645d68")) __declspec(novtable) ISuggestionsRequestedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ISearchSuggestionManager *Sender, ISearchSuggestionsRequestedEventArgs *Args) = 0;
    };

    /* TypedEventHandler<SearchSuggestionManager, RequestingFocusOnKeyboardInputEventArgs> */
    struct __declspec(uuid("bb198760-4739-5559-80e6-f0e1af5355fd")) __declspec(novtable) IFocusRequestedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ISearchSuggestionManager *Sender, IRequestingFocusOnKeyboardInputEventArgs *Args) = 0;
    };

    /* Core.ISearchSuggestionManager */
    struct __declspec(uuid("3f0c50a1-cb9d-497b-b500-3c04ac959ad2")) __declspec(novtable) ISearchSuggestionManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SearchHistoryEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SearchHistoryEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SearchHistoryContext(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SearchHistoryContext(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetLocalContentSuggestionSettings(ILocalContentSuggestionSettings *Settings) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetQuery(HSTRING QueryText) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetQueryWithLanguage(HSTRING QueryText, HSTRING Language) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetQueryWithSearchQueryLinguisticDetails(HSTRING QueryText, HSTRING Language,
                                                                                   ISearchQueryLinguisticDetails *LinguisticDetails) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Suggestions(ISuggestionObservableVector **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddToHistory(HSTRING QueryText) = 0;
        virtual HRESULT STDMETHODCALLTYPE AddToHistoryWithLanguage(HSTRING QueryText, HSTRING Language) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearHistory() = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SuggestionsRequested(ISuggestionsRequestedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SuggestionsRequested(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_RequestingFocusOnKeyboardInput(IFocusRequestedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_RequestingFocusOnKeyboardInput(EventRegistrationToken Token) = 0;
    };

    /* Windows.System.Threading */
    struct __declspec(uuid("faaea667-fbeb-49cb-adb2-71184c556e43")) __declspec(novtable) ITimerElapsedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IThreadPoolTimer *Timer) = 0;
    };

    struct __declspec(uuid("594ebe78-55ea-4a88-a50d-3402ae1f9cf2")) __declspec(novtable) IThreadPoolTimer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Period(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Delay(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    };

    struct __declspec(uuid("1a8a9d02-e482-461b-b8c7-8efad1cce590")) __declspec(novtable) IThreadPoolTimerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreatePeriodicTimer(ITimerElapsedHandler *Handler, wf::TimeSpan Period, IThreadPoolTimer **Timer) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateTimer(ITimerElapsedHandler *Handler, wf::TimeSpan Delay, IThreadPoolTimer **Timer) = 0;
    };

    /* msctf.h, the slots the type to search code calls */
    struct __declspec(uuid("aa80e7f0-2021-11d2-93e0-0060b067b86e")) __declspec(novtable) IKeystrokeManager : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE AdviseKeyEventSink(DWORD ClientId, IUnknown *Sink, BOOL Foreground) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnadviseKeyEventSink(DWORD ClientId) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetForeground(CLSID *ClassId) = 0;
        virtual HRESULT STDMETHODCALLTYPE TestKeyDown(WPARAM WParam, LPARAM LParam, BOOL *Eaten) = 0;
        virtual HRESULT STDMETHODCALLTYPE TestKeyUp(WPARAM WParam, LPARAM LParam, BOOL *Eaten) = 0;
        virtual HRESULT STDMETHODCALLTYPE KeyDown(WPARAM WParam, LPARAM LParam, BOOL *Eaten) = 0;
    };
}

/*
 * Private interfaces of the search code. The names are ours; the IIDs, method order and parameters
 * are Windows'.
 */

/* A query with its IME composition range and the alternatives the IME offered */
struct __declspec(uuid("8ffa42ad-f8c4-44c9-b7d6-67f5f63b90d7")) __declspec(novtable) IQueryAlternatives : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetQuery(PWSTR *Query) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCompositionStart(UINT32 *Start) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCompositionLength(UINT32 *Length) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAlternativeCount(UINT32 *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAlternative(UINT32 Index, PWSTR *Alternative) = 0;
    virtual HRESULT STDMETHODCALLTYPE JoinAlternatives(UINT32 Flags, PWSTR *Query) = 0;
};

/* Fills a SearchQueryLinguisticDetails after it is made */
struct __declspec(uuid("1a5e818e-c4f7-424b-84e4-c1a8ee4302c6")) __declspec(novtable) IQueryDetailsSetup : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetQuery(HSTRING Query) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCompositionStart(UINT32 Start) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCompositionLength(UINT32 Length) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddAlternative(HSTRING Alternative) = 0;
    virtual HRESULT STDMETHODCALLTYPE CopyAlternatives(PWSTR **Alternatives, ULONG *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE MakePaneDetails(IInspectable **Details) = 0;
};

/* The SearchPaneQueryLinguisticDetails view of the same data; the counters return their value */
struct __declspec(uuid("6c18d7e2-8d80-47a3-9594-1aeececa18c3")) __declspec(novtable) ITextAlternatives : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetText(PWSTR *Text) = 0;
    virtual UINT32 STDMETHODCALLTYPE GetCompositionStart() = 0;
    virtual UINT32 STDMETHODCALLTYPE GetCompositionLength() = 0;
    virtual UINT32 STDMETHODCALLTYPE GetAlternativeCount() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAlternative(UINT32 Index, PWSTR *Alternative) = 0;
};

/* One entry of a suggestion collection, as the search broker reads it */
struct __declspec(uuid("3466ad3c-ae26-494e-aba7-b3aa463c8bc0")) __declspec(novtable) ITypeAheadSuggestion : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetText(PWSTR *Text) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTag(PWSTR *Tag) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDetailText(PWSTR *Text) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetImageSource(REFIID Iid, void **Image) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetImageAlternateText(PWSTR *Text) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsSeparator(BOOL *Separator) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsResultItem(BOOL *Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShellItem(REFIID Iid, void **Item) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQueryString(PWSTR *Query) = 0;
};

struct __declspec(uuid("4c04e099-5c25-4810-b51d-114242579584")) __declspec(novtable) ISuggestionCollectionSetup : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE AppendSuggestion(ITypeAheadSuggestion *Suggestion) = 0;
};

struct __declspec(uuid("7c84b891-1c3c-4267-a1cc-3435b8531c0d")) __declspec(novtable) ISuggestionsRequestCompletion : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Complete() = 0;
};

/* What the manager drives on the SuggestionsRequested arguments it raised */
struct __declspec(uuid("0998807f-9816-42e3-aaf5-e5b20ffe0de9")) __declspec(novtable) ISuggestionsRequestedControl : srch::ISearchSuggestionsRequestedEventArgs
{
    virtual HRESULT STDMETHODCALLTYPE CompleteIfNotDeferred() = 0;
    virtual BOOL STDMETHODCALLTYPE IsComplete() = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
};

/* Where a completed request hands its suggestions */
struct __declspec(uuid("f2c3e3d7-1f80-434b-aec8-ddfed4e3d00e")) __declspec(novtable) ISuggestionSink : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Reserved3() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved4() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSuggestionsForQuery(PCWSTR Query, ITypeAheadSuggestion **Suggestions, UINT32 Count) = 0;
};

/* Suggestions as the search broker passes them back; only the broker sees the layout */
struct TW_TYPEAHEAD_ITEM;

/* What the search broker calls back on the manager */
struct __declspec(uuid("510e2e14-c900-4b1b-a81c-a5ddb0dfa079")) __declspec(novtable) ISearchBrokerClient : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetSuggestions(const TW_TYPEAHEAD_ITEM *Items, UINT32 Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE AppendSuggestions(const TW_TYPEAHEAD_ITEM *Items, UINT32 Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE ImageDownloadComplete(UINT64 Id, HBITMAP Bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE AppendSuggestionsToVector(IUnknown *Vector, IQueryAlternatives *Query, PCWSTR Language,
                                                                const TW_TYPEAHEAD_ITEM *Items, UINT32 Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateThumbnailInVector(IUnknown *Vector, UINT64 Id, HBITMAP Bitmap) = 0;
};

struct __declspec(uuid("9a76895c-5dc8-4ed0-868d-bdd3a007cbdd")) __declspec(novtable) IImageDownloadSink : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ImageDownloadComplete(UINT64 Id, HBITMAP Bitmap) = 0;
};

/* Local content settings as the broker takes them */
struct TW_LOCAL_SUGGESTION_SETTINGS
{
    PWSTR AqsFilter;
    UINT32 PropertyCount;
    PWSTR *Properties;
    UINT32 LocationCount;
    IUnknown **Locations;
};

/* LocalContentSuggestionSettings hands its contents out through this */
struct __declspec(uuid("854e00bd-31d0-47bd-9eb3-758b89d613d7")) __declspec(novtable) ILocalSettingsSource : IUnknown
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
    virtual HRESULT STDMETHODCALLTYPE GetSettings(INT32 Flags, TW_LOCAL_SUGGESTION_SETTINGS *Settings) = 0;
};

/* The shell's search broker */
struct __declspec(uuid("1382fca2-6ff7-4775-b1af-87d3b3507e95")) __declspec(novtable) ISearchBroker : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Reserved3() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSettings(UINT32 Flags, const TW_LOCAL_SUGGESTION_SETTINGS *Settings, PCWSTR Context) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetQuery(PCWSTR Query, PCWSTR Language, UINT32 CompositionStart, UINT32 CompositionLength,
                                               PWSTR *Alternatives, ULONG AlternativeCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSuggestions(PCWSTR Query, TW_TYPEAHEAD_ITEM *Items, UINT32 Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddToHistory(PCWSTR Query, PCWSTR Locale) = 0;
    virtual HRESULT STDMETHODCALLTYPE ClearHistory() = 0;
};

/* Search host of the immersive shell broker; it binds a broker client */
struct __declspec(novtable) ISearchBrokerHost : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Connect(ISearchBrokerClient *Client) = 0;
};

/* The immersive shell broker as the search code sees it */
struct __declspec(uuid("9767060c-9476-42e2-8f7b-2f10fd13765c")) __declspec(novtable) ISearchShellBroker : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Reserved3() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved4() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved5() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved8() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved9() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSearchHost(ISearchBrokerHost **Host) = 0;
};

/* A virtual key and its state when a type to search message was taken */
struct TW_KEY_STATE
{
    INT32 VirtualKey;
    SHORT State;
};

/* Keys whose state travels with each type to search message */
constexpr UINT TwTrackedKeyCount = 10;

/* A keyboard message the type to search hook took from the queue */
struct TW_TYPE_TO_SEARCH_MESSAGE
{
    MSG Message;
    UINT32 KeyCount;
    TW_KEY_STATE Keys[TwTrackedKeyCount];
    DWORD ThreadId;
};

/* What the type to search hook drives */
struct __declspec(uuid("af09afac-2365-4bd9-96b7-ef2d04137ca8")) __declspec(novtable) ITypeToSearchTarget : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE BeginTypeToSearch(HWND Window) = 0;
    virtual HRESULT STDMETHODCALLTYPE HandleTypeToSearchMessages(const TW_TYPE_TO_SEARCH_MESSAGE *Messages, UINT32 Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE EndTypeToSearch(const TW_TYPE_TO_SEARCH_MESSAGE *Messages) = 0;
    virtual bool STDMETHODCALLTYPE AcceptsPaste() = 0;
    virtual bool STDMETHODCALLTYPE SwallowsSpace() = 0;
};
