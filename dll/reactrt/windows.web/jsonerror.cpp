/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Data.Json.JsonError
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.hpp"

namespace
{
    /* JsonError has statics only, so activation is left at E_NOTIMPL */
    class JsonErrorFactory final
        : public rt::ActivationFactory<JsonErrorFactory, wdj::IJsonErrorStatics, wdj::IJsonErrorStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Json.JsonError"; }

        STDMETHODIMP
        GetJsonStatus(
            INT32 Result,
            wdj::JsonErrorStatus *Status) override
        {
            if (!Status)
                return E_POINTER;

            switch (Result)
            {
                case JsonTooDeep:
                    *Status = wdj::JsonErrorStatus_ImplementationLimit;
                    break;
                case WEB_E_INVALID_JSON_STRING:
                    *Status = wdj::JsonErrorStatus_InvalidJsonString;
                    break;
                case WEB_E_INVALID_JSON_NUMBER:
                    *Status = wdj::JsonErrorStatus_InvalidJsonNumber;
                    break;
                case WEB_E_JSON_VALUE_NOT_FOUND:
                    *Status = wdj::JsonErrorStatus_JsonValueNotFound;
                    break;
                default:
                    *Status = wdj::JsonErrorStatus_Unknown;
                    break;
            }
            return S_OK;
        }

        /* The Windows 8.0 name of the same call */
        STDMETHODIMP
        GetStatus(
            INT32 Result,
            wdj::JsonErrorStatus *Status) override
        {
            return GetJsonStatus(Result, Status);
        }
    };
}

HRESULT
JsonCreateErrorFactory(
    _Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<JsonErrorFactory>(Factory);
}
