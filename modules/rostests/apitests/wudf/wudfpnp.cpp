/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Tests for the PnP routing and ADD_DEVICE record rules the reflector and host share
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <wchar.h>
#undef WIN32_NO_STATUS

#include <wdmdefs.h>
#include <wudfpnp.h>

static
VOID
TestRoutes(VOID)
{
    ULONG Route;

    Route = WudfPnpRoute(IRP_MJ_PNP, IRP_MN_START_DEVICE);
    ok_hex(Route, WUDF_ROUTE_TO_HOST | WUDF_ROUTE_HOST_MUST_PROCESS | WUDF_ROUTE_FORWARD_ON_SUCCESS | WUDF_ROUTE_STATE_CHANGING);

    Route = WudfPnpRoute(IRP_MJ_PNP, IRP_MN_REMOVE_DEVICE);
    ok_hex(Route, WUDF_ROUTE_TO_HOST | WUDF_ROUTE_HOST_CANNOT_FAIL | WUDF_ROUTE_SYNCHRONOUS |
                  WUDF_ROUTE_HOST_MUST_PROCESS | WUDF_ROUTE_STATE_CHANGING);

    Route = WudfPnpRoute(IRP_MJ_PNP, IRP_MN_QUERY_REMOVE_DEVICE);
    ok(Route & WUDF_ROUTE_IGNORE_HOST_PROBLEM, "QUERY_REMOVE route 0x%lx\n", Route);

    ok_hex(WudfPnpRoute(IRP_MJ_PNP, IRP_MN_QUERY_CAPABILITIES), WUDF_ROUTE_TO_HOST);
    ok_hex(WudfPnpRoute(IRP_MJ_PNP, IRP_MN_QUERY_ID), WUDF_ROUTE_IGNORE_FAILURE);
    ok_hex(WudfPnpRoute(IRP_MJ_PNP, IRP_MN_QUERY_DEVICE_RELATIONS), WUDF_ROUTE_IGNORE_FAILURE);
    ok_hex(WudfPnpRoute(IRP_MJ_PNP, IRP_MN_FILTER_RESOURCE_REQUIREMENTS), 0);
    ok_hex(WudfPnpRoute(IRP_MJ_PNP, IRP_MN_SURPRISE_REMOVAL + 1), WUDF_ROUTE_IGNORE_FAILURE);

    ok_hex(WudfPnpRoute(IRP_MJ_POWER, IRP_MN_SET_POWER),
           WUDF_ROUTE_TO_HOST | WUDF_ROUTE_HOST_CANNOT_FAIL | WUDF_ROUTE_STATE_CHANGING);
    ok_hex(WudfPnpRoute(IRP_MJ_POWER, IRP_MN_QUERY_POWER), WUDF_ROUTE_TO_HOST);
    ok_hex(WudfPnpRoute(IRP_MJ_POWER, IRP_MN_WAIT_WAKE), WUDF_ROUTE_TO_HOST);
    ok_hex(WudfPnpRoute(IRP_MJ_POWER, IRP_MN_POWER_SEQUENCE), WUDF_ROUTE_IGNORE_FAILURE);

    ok_hex(WudfPnpRoute(IRP_MJ_READ, 0), WUDF_ROUTE_IGNORE_FAILURE);
}

static
VOID
TestDefaultHandling(VOID)
{
    BOOLEAN Force;
    BOOLEAN Callback;
    ULONG Route;
    UCHAR Minor;

    Callback = WudfHostDefaultHandling(IRP_MJ_PNP, IRP_MN_START_DEVICE, &Force);
    ok(Callback && Force, "START: callback %u, force %u\n", Callback, Force);

    Callback = WudfHostDefaultHandling(IRP_MJ_PNP, IRP_MN_QUERY_CAPABILITIES, &Force);
    ok(Callback && !Force, "QUERY_CAPABILITIES: callback %u, force %u\n", Callback, Force);

    Callback = WudfHostDefaultHandling(IRP_MJ_PNP, IRP_MN_REMOVE_DEVICE, &Force);
    ok(!Callback && Force, "REMOVE: callback %u, force %u\n", Callback, Force);

    Callback = WudfHostDefaultHandling(IRP_MJ_PNP, IRP_MN_QUERY_PNP_DEVICE_STATE, &Force);
    ok(!Callback && !Force, "QUERY_PNP_DEVICE_STATE: callback %u, force %u\n", Callback, Force);

    Callback = WudfHostDefaultHandling(IRP_MJ_POWER, IRP_MN_SET_POWER, &Force);
    ok(!Callback && Force, "SET_POWER: callback %u, force %u\n", Callback, Force);

    Callback = WudfHostDefaultHandling(IRP_MJ_POWER, IRP_MN_WAIT_WAKE, &Force);
    ok(!Callback && !Force, "WAIT_WAKE: callback %u, force %u\n", Callback, Force);

    /* A host with no driver must never trip the reflector's critical failure check */
    for (Minor = 0; Minor <= WUDF_ROUTE_PNP_LAST; Minor++)
    {
        Route = WudfPnpRoute(IRP_MJ_PNP, Minor);
        WudfHostDefaultHandling(IRP_MJ_PNP, Minor, &Force);
        if (Route & (WUDF_ROUTE_HOST_MUST_PROCESS | WUDF_ROUTE_HOST_CANNOT_FAIL))
            ok(Force, "PnP minor 0x%x needs success, route 0x%lx\n", Minor, Route);
    }

    for (Minor = 0; Minor <= WUDF_ROUTE_POWER_LAST; Minor++)
    {
        Route = WudfPnpRoute(IRP_MJ_POWER, Minor);
        WudfHostDefaultHandling(IRP_MJ_POWER, Minor, &Force);
        if (Route & (WUDF_ROUTE_HOST_MUST_PROCESS | WUDF_ROUTE_HOST_CANNOT_FAIL))
            ok(Force, "power minor 0x%x needs success, route 0x%lx\n", Minor, Route);
    }
}

static
VOID
TestImageFileName(VOID)
{
    static const WCHAR Path[] = L"\\SystemRoot\\System32\\drivers\\UMDF\\Test.dll";
    static const WCHAR Bare[] = L"Test.dll";
    PCWSTR Name;
    ULONG Cb;

    Name = WudfImageFileName(Path, RTL_NUMBER_OF(Path), &Cb);
    ok(wcscmp(Name, L"Test.dll") == 0, "name %S\n", Name);
    ok_eq_ulong(Cb, (ULONG)sizeof(L"Test.dll"));

    /* No directory: the count leaves the NUL out, so such a module never matches a record */
    Name = WudfImageFileName(Bare, RTL_NUMBER_OF(Bare), &Cb);
    ok(Name == Bare, "bare name moved to %p\n", Name);
    ok_eq_ulong(Cb, (ULONG)(sizeof(L"Test.dll") - sizeof(WCHAR)));

    ok_eq_ulong(WudfModuleRecordSize(8), 0x1CUL + 9 * sizeof(WCHAR));
}

static
VOID
TestModuleRecords(VOID)
{
    static const WCHAR Driver[] = L"\\SystemRoot\\System32\\drivers\\UMDF\\Test.dll";
    UCHAR Buffer[0x100];
    PWUDF_MODULE_RECORD Record = (PWUDF_MODULE_RECORD)Buffer;
    SIZE_T Consumed = 0;
    SIZE_T First;
    ULONG NameCb;

    memset(Buffer, 0xCC, sizeof(Buffer));

    ok(WudfAppendModuleRecord(Buffer, sizeof(Buffer), &Consumed, Driver, 15), "first record refused\n");
    ok_eq_size(Consumed, (SIZE_T)WudfModuleRecordSize(8));
    ok_eq_ulong(Record->RecordCb, (ULONG)Consumed);
    ok_eq_ulong(Record->MinorVersion, 15UL);
    ok_eq_ulong(Record->PdbAge, 0UL);
    ok(wcscmp(Record->ImageName, L"Test.dll") == 0, "record name %S\n", Record->ImageName);

    /* The reflector matches on this length */
    WudfImageFileName(Driver, RTL_NUMBER_OF(Driver), &NameCb);
    ok_eq_ulong(Record->RecordCb - WUDF_MODULE_RECORD_HEADER, NameCb);

    First = Consumed;
    ok(WudfAppendModuleRecord(Buffer, sizeof(Buffer), &Consumed, L"C:\\Other\\TEST.DLL", 33), "duplicate refused\n");
    ok_eq_size(Consumed, First);

    ok(WudfAppendModuleRecord(Buffer, sizeof(Buffer), &Consumed, L"NoDirectory.dll", 1), "bare path refused\n");
    ok(WudfAppendModuleRecord(Buffer, sizeof(Buffer), &Consumed, L"C:\\Trailing\\", 1), "empty name refused\n");
    ok_eq_size(Consumed, First);

    ok(WudfAppendModuleRecord(Buffer, sizeof(Buffer), &Consumed, L"C:\\x\\WdfCx.dll", 31), "second record refused\n");
    ok_eq_size(Consumed, First + WudfModuleRecordSize(9));

    /* A record that does not fit stops the list and leaves the buffer alone */
    First = Consumed;
    ok(!WudfAppendModuleRecord(Buffer, First + WudfModuleRecordSize(5) - 1, &Consumed, L"C:\\x\\Short", 0),
       "record past the end accepted\n");
    ok_eq_size(Consumed, First);
}

START_TEST(wudfpnp)
{
    TestRoutes();
    TestDefaultHandling();
    TestImageFileName();
    TestModuleRecords();
}
