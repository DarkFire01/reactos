/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Verification macros shared by the host and the framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

struct IUMDFPlatform;

/*
 * A failed check stops the host through IUMDFPlatform2. Each macro below
 * expands to a group of WudfVerify arguments:
 *   category: stop type, error class, error code
 *   check:    message, test result
 */

#define WUDF_WIDEN2(x) L ## x
#define WUDF_WIDEN(x) WUDF_WIDEN2(x)

/* Error code placeholder for checks that have no dedicated code */
#define TODO __LINE__

#define INTERNAL WdfInternalError, WdfErrorClass_Undefined, 0
#define DRIVER(Class, Code) WdfDriverError, WdfErrorClass_##Class, (ULONG)(Code)

#define CHECK(Message, Condition) (Message), ((Condition) ? true : false)
#define CHECK_TODO(Condition) CHECK("Unexpected", Condition)
#define VERIFY(Condition) CHECK("Unexpected", Condition)
#define CHECK_NOT_NULL(Pointer) CHECK(#Pointer " should not be NULL", (Pointer) != NULL)
#define CHECK_NULL(Pointer) CHECK(#Pointer " should be NULL", (Pointer) == NULL)
#define CHECK_HANDLE(Handle) CHECK(#Handle " should be a valid handle", \
                                   (Handle) != NULL && (Handle) != INVALID_HANDLE_VALUE)
#define CHECK_HR(Hr) CHECK("Unexpected failure", SUCCEEDED(Hr))
#define CHECK_QI(Hr, Pointer) CHECK("Unexpected failure in QueryInterface", \
                                    SUCCEEDED(Hr) && (Pointer) != NULL)
#define TRAPMSG(Message) (Message), false

#define FX_VERIFY_WITH_NAME(Category, Check, ActiveDriver)       \
    WudfVerify(WdfComponentFramework, g_IUMDFPlatform,           \
               WUDF_WIDEN(__FILE__), __LINE__, __FUNCTION__,     \
               Category, Check, (PSTR)(ActiveDriver))

#define FX_VERIFY(Category, Check) FX_VERIFY_WITH_NAME(Category, Check, NULL)

#define FX_VERIFY_BUGCHECK(Code, Message, ActiveDriver, File, Line, Function)  \
    WudfVerify(WdfComponentFramework, g_IUMDFPlatform, (File), (Line),         \
               (Function), WdfDriverError, WdfErrorClass_BadAction,            \
               (ULONG)(Code), (Message), false, (PSTR)(ActiveDriver))

/* WudfVerify is declared in wdfplatformimpl.h */

class CHostFxUtil
{
public:
    /**
     * @brief Maps an HRESULT from the host to the NTSTATUS a driver sees.
     */
    static
    NTSTATUS
    NtStatusFromHr(
        _In_ HRESULT Hr,
        _In_ ULONG DriverMajorVersion,
        _In_ ULONG DriverMinorVersion,
        _In_ BOOL PreserveCompatibility);
};
