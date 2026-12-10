/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver manager pooling rules and the host hand off to the reflector
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudftest.h"

#include <wudfdmpolicy.h>

#define TEST_PORT_A L"\\UMDFCommunicationPorts\\WUDF\\HostProcess-11111111-2222-3333-4444-555555555555"
#define TEST_PORT_B L"\\UMDFCommunicationPorts\\WUDF\\HostProcess-66666666-7777-8888-9999-aaaaaaaaaaaa"
#define TEST_PORT_C L"\\UMDFCommunicationPorts\\WUDF\\HostProcess-bbbbbbbb-cccc-dddd-eeee-ffffffffffff"
#define TEST_PORT_D L"\\UMDFCommunicationPorts\\WUDF\\HostProcess-01234567-89ab-cdef-0123-456789abcdef"
#define TEST_LIFETIME L"fedcba98-7654-3210-fedc-ba9876543210"
#define TEST_PDO L"\\Device\\00000042"

static
VOID
TestPooling(VOID)
{
    ULONG Tags;
    PCWSTR Pool;

    ok(!DmDriverAllowsPooling(0, 0), "UMDF 0.0 pooled\n");
    ok(!DmDriverAllowsPooling(1, 9), "UMDF 1.9 pooled\n");
    ok(!DmDriverAllowsPooling(1, 10), "UMDF 1.10 pooled\n");
    ok(DmDriverAllowsPooling(1, 11), "UMDF 1.11 not pooled\n");
    ok(DmDriverAllowsPooling(1, 33), "UMDF 1.33 not pooled\n");
    ok(DmDriverAllowsPooling(2, 0), "UMDF 2.0 not pooled\n");
    ok(DmDriverAllowsPooling(2, 33), "UMDF 2.33 not pooled\n");

    Tags = 0;
    Pool = DmPickDefaultPool(WUDFDM_SHARING_NONE, FALSE, TRUE, WUDFDM_PRIORITY_NORMAL, TRUE, &Tags);
    ok(Pool == NULL && Tags == 0, "sharing off: %S tags 0x%lx\n", Pool, Tags);

    Tags = 0;
    Pool = DmPickDefaultPool(WUDFDM_SHARING_RECENT_DRIVERS, TRUE, TRUE, WUDFDM_PRIORITY_NORMAL, TRUE, &Tags);
    ok(Pool == NULL && Tags == WUDFDM_TAG_DEVICE_GROUP, "own group: %S tags 0x%lx\n", Pool, Tags);

    Tags = 0;
    Pool = DmPickDefaultPool(WUDFDM_SHARING_RECENT_DRIVERS, FALSE, FALSE, WUDFDM_PRIORITY_NORMAL, TRUE, &Tags);
    ok(Pool == NULL && Tags == WUDFDM_TAG_SHARING_DISABLED, "device opted out: %S tags 0x%lx\n", Pool, Tags);

    Tags = 0;
    Pool = DmPickDefaultPool(WUDFDM_SHARING_RECENT_DRIVERS, FALSE, TRUE, WUDFDM_PRIORITY_NORMAL, FALSE, &Tags);
    ok(Pool == NULL && Tags == 0, "old driver: %S tags 0x%lx\n", Pool, Tags);

    Tags = 0;
    Pool = DmPickDefaultPool(WUDFDM_SHARING_ALL, FALSE, TRUE, WUDFDM_PRIORITY_NORMAL, FALSE, &Tags);
    ok(Pool != NULL && wcscmp(Pool, L"WudfDefaultDevicePool") == 0 && Tags == WUDFDM_TAG_DEFAULT_POOL,
       "old driver, share all: %S tags 0x%lx\n", Pool, Tags);

    Tags = 0;
    Pool = DmPickDefaultPool(WUDFDM_SHARING_RECENT_DRIVERS, FALSE, TRUE, WUDFDM_PRIORITY_NORMAL, TRUE, &Tags);
    ok(Pool != NULL && wcscmp(Pool, L"WudfDefaultDevicePool") == 0 && Tags == WUDFDM_TAG_DEFAULT_POOL,
       "normal priority: %S tags 0x%lx\n", Pool, Tags);

    Tags = 0;
    Pool = DmPickDefaultPool(WUDFDM_SHARING_RECENT_DRIVERS, FALSE, TRUE, WUDFDM_PRIORITY_HIGH, TRUE, &Tags);
    ok(Pool != NULL && wcscmp(Pool, L"WudfDefaultDevicePoolPriorityHigh") == 0 && Tags == WUDFDM_TAG_HIGH_POOL,
       "high priority: %S tags 0x%lx\n", Pool, Tags);
}

static
VOID
TestCommandLine(VOID)
{
    static const WCHAR Expected[] =
        L"\"c:\\reactos\\system32\\wudfhost.exe\" -HostGUID:{193a1820-d9ac-4997-8c55-be817523f6aa} "
        L"-IoEventPortName:" TEST_PORT_A L" -SystemEventPortName:" TEST_PORT_C L" "
        L"-IoCancelEventPortName:" TEST_PORT_B L" -NonStateChangingEventPortName:" TEST_PORT_D L" "
        L"-LifetimeId:" TEST_LIFETIME L" -DeviceGroupId:WudfDefaultDevicePool -HostArg:0";
    static const WCHAR ExpectedOwn[] =
        L"\"c:\\reactos\\system32\\wudfhost.exe\" -HostGUID:{193a1820-d9ac-4997-8c55-be817523f6aa} "
        L"-IoEventPortName:" TEST_PORT_A L" -SystemEventPortName:" TEST_PORT_C L" "
        L"-IoCancelEventPortName:" TEST_PORT_B L" -NonStateChangingEventPortName:" TEST_PORT_D L" "
        L"-LifetimeId:" TEST_LIFETIME L" -DeviceGroupId: -HostArg:35";
    PWSTR CommandLine;

    ok(DmHostArgument(0, 0) == 0, "host argument 0x%I64x\n", DmHostArgument(0, 0));
    ok(DmHostArgument(3, 2) == 0x23, "host argument 0x%I64x\n", DmHostArgument(3, 2));
    ok(DmHostArgument(0x13, 0x12) == 0x23, "host argument not masked: 0x%I64x\n", DmHostArgument(0x13, 0x12));

    CommandLine = DmFormatHostCommandLine(L"c:\\reactos\\system32\\wudfhost.exe",
                                          L"{193a1820-d9ac-4997-8c55-be817523f6aa}",
                                          TEST_PORT_A,
                                          TEST_PORT_C,
                                          TEST_PORT_B,
                                          TEST_PORT_D,
                                          TEST_LIFETIME,
                                          WUDFDM_POOL_DEFAULT,
                                          DmHostArgument(0, 0));
    ok(CommandLine != NULL, "no command line\n");
    if (CommandLine != NULL)
    {
        ok(wcscmp(CommandLine, Expected) == 0, "pooled command line:\n%S\n", CommandLine);
        DmFreePolicyBuffer(CommandLine);
    }

    CommandLine = DmFormatHostCommandLine(L"c:\\reactos\\system32\\wudfhost.exe",
                                          L"{193a1820-d9ac-4997-8c55-be817523f6aa}",
                                          TEST_PORT_A,
                                          TEST_PORT_C,
                                          TEST_PORT_B,
                                          TEST_PORT_D,
                                          TEST_LIFETIME,
                                          NULL,
                                          DmHostArgument(3, 2));
    ok(CommandLine != NULL, "no command line\n");
    if (CommandLine != NULL)
    {
        ok(wcscmp(CommandLine, ExpectedOwn) == 0, "own host command line:\n%S\n", CommandLine);
        DmFreePolicyBuffer(CommandLine);
    }
}

static
VOID
TestDebugMode(VOID)
{
    ok(WudfNormalizeDebugMode(0) == 0, "0 -> 0x%lx\n", WudfNormalizeDebugMode(0));
    ok(WudfNormalizeDebugMode(6) == 0, "6 -> 0x%lx\n", WudfNormalizeDebugMode(6));
    ok(WudfNormalizeDebugMode(1) == 1, "1 -> 0x%lx\n", WudfNormalizeDebugMode(1));
    ok(WudfNormalizeDebugMode(3) == 3, "3 -> 0x%lx\n", WudfNormalizeDebugMode(3));
    ok(WudfNormalizeDebugMode(5) == 5, "5 -> 0x%lx\n", WudfNormalizeDebugMode(5));
    ok(WudfNormalizeDebugMode(0xFF) == 7, "0xFF -> 0x%lx\n", WudfNormalizeDebugMode(0xFF));
    ok(WudfReportedDebugMode(6) == 0, "reported 6 -> 0x%lx\n", WudfReportedDebugMode(6));
    ok(WudfReportedDebugMode(0x0F) == 7, "reported 0xF -> 0x%lx\n", WudfReportedDebugMode(0x0F));
}

static
VOID
TestSetProcessId(VOID)
{
    PWDFPROCMGMT_IOCTL_SET_PROCESS_ID Request;
    SIZE_T Length;
    WCHAR Saved;

    Request = DmBuildSetProcessId((HANDLE)(ULONG_PTR)0x1234,
                                  60,
                                  3,
                                  WudfServiceTypeDriver,
                                  TEST_PORT_A,
                                  TEST_PORT_B,
                                  TEST_PORT_C,
                                  TEST_PORT_D,
                                  TEST_LIFETIME,
                                  TEST_PDO,
                                  &Length);
    ok(Request != NULL, "no request\n");
    if (Request == NULL)
        return;

    ok(Length == 0x46C + sizeof(TEST_PDO), "length 0x%Ix\n", Length);
    ok(Request->Header.Message == WdfProcMgmt_Message_Reserved, "message 0x%x\n", Request->Header.Message);
    ok(Request->ProcessHandle == (HANDLE)(ULONG_PTR)0x1234, "handle %p\n", Request->ProcessHandle);
    ok(Request->ProcessTimeout == 60, "timeout %lu\n", Request->ProcessTimeout);
    ok(Request->DebugModeFlags == 3, "debug flags 0x%lx\n", Request->DebugModeFlags);
    ok(Request->ServiceType == WudfServiceTypeDriver, "service type %d\n", Request->ServiceType);
    ok(wcscmp(Request->IoEventPortName, TEST_PORT_A) == 0, "io port %S\n", Request->IoEventPortName);
    ok(wcscmp(Request->IoCancelPortName, TEST_PORT_B) == 0, "cancel port %S\n", Request->IoCancelPortName);
    ok(wcscmp(Request->SystemEventPortName, TEST_PORT_C) == 0, "system port %S\n", Request->SystemEventPortName);
    ok(wcscmp(Request->NonStateChangingEventPortName, TEST_PORT_D) == 0,
       "non state changing port %S\n", Request->NonStateChangingEventPortName);
    ok(wcscmp(Request->LifetimeId, TEST_LIFETIME) == 0, "lifetime %S\n", Request->LifetimeId);
    ok(wcscmp(Request->PdoName, TEST_PDO) == 0, "pdo %S\n", Request->PdoName);

    ok(WudfCheckSetProcessId(Request, Length) == STATUS_SUCCESS, "valid request rejected\n");
    ok(WudfCheckSetProcessId(Request, 0) == STATUS_BUFFER_TOO_SMALL, "empty request\n");
    ok(WudfCheckSetProcessId(Request, 0x46C) == STATUS_INVALID_PARAMETER, "no PDO name\n");
    ok(WudfCheckSetProcessId(Request, Length - 1) == STATUS_INVALID_PARAMETER, "odd length\n");
    ok(WudfCheckSetProcessId(Request, Length - sizeof(WCHAR)) == STATUS_INVALID_PARAMETER, "cut PDO name\n");

    /* The PDO name has to end right at the end of the buffer */
    Saved = Request->PdoName[2];
    Request->PdoName[2] = UNICODE_NULL;
    ok(WudfCheckSetProcessId(Request, Length) == STATUS_INVALID_PARAMETER, "short PDO name\n");
    Request->PdoName[2] = Saved;

    Request->IoCancelPortName[0] = UNICODE_NULL;
    ok(WudfCheckSetProcessId(Request, Length) == STATUS_INVALID_PARAMETER, "empty cancel port\n");
    Request->IoCancelPortName[0] = L'\\';

    Request->LifetimeId[38] = L'x';
    Request->LifetimeId[37] = L'x';
    Request->LifetimeId[36] = L'x';
    ok(WudfCheckSetProcessId(Request, Length) == STATUS_INVALID_PARAMETER, "unterminated lifetime\n");

    DmFreePolicyBuffer(Request);

    /* Companions carry no non state changing port, and none is required */
    Request = DmBuildSetProcessId((HANDLE)(ULONG_PTR)0x1234,
                                  MAXULONG,
                                  6,
                                  WudfServiceTypeCompanion,
                                  TEST_PORT_A,
                                  TEST_PORT_B,
                                  TEST_PORT_C,
                                  TEST_PORT_D,
                                  TEST_LIFETIME,
                                  TEST_PDO,
                                  &Length);
    ok(Request != NULL, "no companion request\n");
    if (Request == NULL)
        return;

    ok(Request->NonStateChangingEventPortName[0] == UNICODE_NULL, "companion got %S\n",
       Request->NonStateChangingEventPortName);
    ok(Request->DebugModeFlags == 0, "debug flags without bit 0: 0x%lx\n", Request->DebugModeFlags);
    ok(Request->ProcessTimeout == MAXULONG, "timeout %lu\n", Request->ProcessTimeout);
    ok(WudfCheckSetProcessId(Request, Length) == STATUS_SUCCESS, "companion request rejected\n");

    Request->ServiceType = WudfServiceTypeDriver;
    ok(WudfCheckSetProcessId(Request, Length) == STATUS_INVALID_PARAMETER, "driver without fourth port\n");

    DmFreePolicyBuffer(Request);
}

START_TEST(wudfdm)
{
    TestPooling();
    TestCommandLine();
    TestDebugMode();
    TestSetProcessId();
}
