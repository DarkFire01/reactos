/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     COM resource interfaces used by desktop XAML
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* {dbce7e40-7345-439d-b12c-114a11819a09} */
static const CLSID ClsidMrtResourceManager = { 0xdbce7e40, 0x7345, 0x439d, { 0xb1, 0x2c, 0x11, 0x4a, 0x11, 0x81, 0x9a, 0x09 } };

struct __declspec(uuid("130a2f65-2be7-4309-9a58-a9052ff2b61c")) __declspec(novtable) IMrtResourceManager : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Initialize() = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeForCurrentApplication() = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeForPackage(_In_ PCWSTR PackageName) = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeForFile(_In_ PCWSTR PriPath) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMainResourceMap(_In_ REFIID Iid, _Outptr_ void **Map) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResourceMap(_In_ PCWSTR Name, _In_ REFIID Iid, _Outptr_ void **Map) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDefaultContext(_In_ REFIID Iid, _Outptr_ void **Context) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetReference(_In_ REFIID Iid, _Outptr_ void **Reference) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsResourceReference(_In_ PCWSTR Text, _Out_ BOOL *IsReference) = 0;
};

struct __declspec(uuid("439dd7c9-0eeb-4715-baa7-f0877694e616")) __declspec(novtable) IMrtResourceManager2 : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE InitializeForPackageFile(_In_ PCWSTR PackageName, _In_ PCWSTR PriPath) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryInitializeForCurrentApplication() = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeForInboxApplication(_In_ PCWSTR Name, _In_ PCWSTR PriPath) = 0;
};

struct IPriValue;

struct __declspec(uuid("e3c22b30-8502-4b2f-9133-559674587e51")) __declspec(novtable) IPriContext : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetLanguage(_Outptr_ PWSTR *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetHomeRegion(_Outptr_ PWSTR *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLayoutDirection(_Out_ UINT *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTargetSize(_Out_ USHORT *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetScale(_Out_ UINT *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetContrast(_Out_ UINT *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAlternateForm(_Outptr_ PWSTR *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQualifierValue(_In_ PCWSTR Name, _Outptr_ PWSTR *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLanguage(_In_ PCWSTR Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetHomeRegion(_In_ PCWSTR Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLayoutDirection(_In_ UINT Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetTargetSize(_In_ USHORT Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetScale(_In_ UINT Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetContrast(_In_ UINT Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetAlternateForm(_In_ PCWSTR Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetQualifierValue(_In_ PCWSTR Name, _In_ PCWSTR Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE TrySetQualifierValue(_In_ PCWSTR Name, _In_ PCWSTR Value, _Out_ UINT *Set) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reset() = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetQualifierValue(_In_ PCWSTR Name) = 0;
    virtual HRESULT STDMETHODCALLTYPE Clone(_Outptr_ IPriContext **Context) = 0;
    virtual HRESULT STDMETHODCALLTYPE OverrideToMatch(_In_ IPriValue *Candidate) = 0;
};

struct __declspec(uuid("998cae81-2106-4253-9c01-1c0db7b69f84")) __declspec(novtable) IPriScale : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetIntegerScale(_Out_ UINT *Scale) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetIntegerScale(_In_ UINT Scale) = 0;
};

struct __declspec(uuid("50c5bea6-0bf1-4829-9945-920c64f27eb5")) __declspec(novtable) IPriProfile : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE IsSystemComponentProfile(_Out_ BOOL *System) = 0;
};

struct IUri;
struct __declspec(uuid("6e21e72b-b9b0-42ae-a686-983cf784edcd")) __declspec(novtable) IPriMap : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetUri(_Outptr_ PWSTR *Uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSubtree(_In_ PCWSTR Path, _Outptr_ IPriMap **Map) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetString(_In_ PCWSTR Name, _Outptr_ PWSTR *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStringForContext(_In_ IPriContext *Context, _In_ PCWSTR Name, _Outptr_ PWSTR *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFilePath(_In_ PCWSTR Name, _Outptr_ PWSTR *Path) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFilePathForContext(_In_ IPriContext *Context, _In_ PCWSTR Name, _Outptr_ PWSTR *Path) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNamedResourceCount(_Out_ UINT *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNamedResourceUri(_In_ UINT Index, _Outptr_ PWSTR *Uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNamedResource(_In_ PCWSTR Name, _In_ REFIID Iid, _Outptr_ void **Object) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFullyQualifiedReference(_In_ PCWSTR Name, _In_opt_ PCWSTR Value, _Outptr_ PWSTR *Reference) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFilePathByUri(_In_ IUri *Uri, _Outptr_ PWSTR *Path) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFilePathForContextByUri(_In_ IPriContext *Context, _In_ IUri *Uri, _Outptr_ PWSTR *Path) = 0;
};

struct PriAttribute
{
    PWSTR Name;
    PWSTR Value;
    BOOL Default;
    UINT Priority;
    double Score;
};

struct __declspec(uuid("f98ce1cb-901b-41f4-bf42-83d51895e1e2")) __declspec(novtable) IPriValue : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ToString(_Outptr_ PWSTR *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE ToFilePath(_Outptr_ PWSTR *Path) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetType(_Outptr_ PWSTR *Type) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQualifierCount(_Out_ UINT *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQualifier(_In_ UINT Index, _Out_ PriAttribute *Qualifier) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQualifierValue(_In_ PCWSTR Name, _Outptr_ PWSTR *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsDefault(_Out_ BOOL *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsMatchAsDefault(_Out_ BOOL *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsMatch(_Out_ BOOL *Value) = 0;
};

struct __declspec(uuid("8c09fa9c-1846-4e32-b36c-93e2b94395cf")) __declspec(novtable) IPriData : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ToStream(_Outptr_ IStream **Stream) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetOrigin(_Outptr_ PWSTR *Origin) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQuery(_Outptr_ PWSTR *Query) = 0;
};

struct __declspec(uuid("5ec76092-dc01-4023-94f5-2000564d2c47")) __declspec(novtable) IPriResults : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetCount(_Out_ UINT *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCandidate(_In_ UINT Index, _Outptr_ IPriValue **Candidate) = 0;
};

struct __declspec(uuid("c2ac6f97-54f2-445a-8f62-d87b9537f9b2")) __declspec(novtable) IPriName : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetUri(_Outptr_ PWSTR *Uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCandidateCount(_Out_ UINT *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCandidate(_In_ UINT Index, _Outptr_ IPriValue **Candidate) = 0;
    virtual HRESULT STDMETHODCALLTYPE Resolve(_Outptr_ IPriValue **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResolveForContext(_In_ IPriContext *Context, _Outptr_ IPriValue **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResolveAll(_Outptr_ IPriResults **Results) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResolveAllForContext(_In_ IPriContext *Context, _Outptr_ IPriResults **Results) = 0;
};

struct __declspec(uuid("2fe6ec6e-da7e-4b2a-a8f9-90b289061f20")) __declspec(novtable) IPriStreams : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetStream(_In_ PCWSTR Name, _Outptr_ IStream **Stream) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStreamForContext(_In_ IPriContext *Context, _In_ PCWSTR Name, _Outptr_ IStream **Stream) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCandidateWithQuery(_In_ PCWSTR Name, _Outptr_ IPriData **Data) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCandidateForContext(_In_ IPriContext *Context, _In_ PCWSTR Name, _Outptr_ IPriData **Data) = 0;
};
