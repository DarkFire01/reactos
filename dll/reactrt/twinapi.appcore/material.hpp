/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Material interfaces for XAML content roots
 */

#pragma once

#include <inspectable.h>
#include <eventtoken.h>

namespace material
{
    struct __declspec(uuid("18da40a4-3276-5448-9166-6a83278d2d1b")) IMaterialChanged : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IInspectable *Sender, _In_opt_ IInspectable *Args) = 0;
    };

    struct __declspec(uuid("98827327-fd4e-49c6-8d27-34fd1e3b2c54")) IMaterialValues : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetFirst(_Out_ UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSecond(_Out_ UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Changed(_In_ IMaterialChanged *Handler, _Out_ EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Changed(_In_ EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("cada6c3f-d3a3-4dd3-9984-569aa9f5c8f1")) IMaterialDefaults : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetDefault(_Outptr_ IMaterialValues **Values) = 0;
    };

    struct __declspec(uuid("2869475c-a273-4112-afbb-2805da0fb546")) IMaterialUpdate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE SetFirst(_In_ UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetFirst(_Out_ UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetSecond(_In_ UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSecond(_Out_ UINT32 *Value) = 0;
    };
}
