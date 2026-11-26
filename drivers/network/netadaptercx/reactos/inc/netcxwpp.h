/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WPP trace function expansion without tracewpp
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Every generated .tmh file includes this header. The trace calls keep their
 * control flow from the upstream PRE/POST macros, only the message is dropped.
 */

#pragma once

#ifndef TRACE_LEVEL_ERROR
#define TRACE_LEVEL_NONE        0
#define TRACE_LEVEL_CRITICAL    1
#define TRACE_LEVEL_FATAL       1
#define TRACE_LEVEL_ERROR       2
#define TRACE_LEVEL_WARNING     3
#define TRACE_LEVEL_INFORMATION 4
#define TRACE_LEVEL_VERBOSE     5
#endif

/* Keeps message arguments referenced without evaluating them */
template<typename... TArgs>
inline
bool
NetCxWppSink(
    _In_ TArgs const &...)
{
    return false;
}

#define NETCX_WPP_MESSAGE(...) ((void)(false && NetCxWppSink(__VA_ARGS__)))

#define WPP_INIT_TRACING(DriverObject, RegistryPath) ((void)(DriverObject), (void)(RegistryPath))
#define WPP_CLEANUP(DriverObject) ((void)(DriverObject))

#define LogError(Flag, ...) NETCX_WPP_MESSAGE(__VA_ARGS__)
#define LogWarning(Flag, ...) NETCX_WPP_MESSAGE(__VA_ARGS__)
#define LogInfo(Flag, ...) NETCX_WPP_MESSAGE(__VA_ARGS__)
#define LogVerbose(Flag, ...) NETCX_WPP_MESSAGE(__VA_ARGS__)

/* The message slot only runs on failure, so it names where the failure happened */
#define NETCX_WPP_REPORT(Expr) \
    DbgPrint("NetAdapterCx: %s(%d): %s\n", __FILE__, __LINE__, #Expr)

#define NETCX_WPP_REPORT_STATUS(Expr, Status) \
    DbgPrint("NetAdapterCx: %s(%d): %s failed 0x%08lx\n", __FILE__, __LINE__, #Expr, (ULONG)(Status))

#define NETCX_WPP_FUNC(Pre, Post, Comp, Level, Expr, ...) \
    Pre(Comp, Level, Expr) NETCX_WPP_REPORT(Expr); NETCX_WPP_MESSAGE(__VA_ARGS__) Post(Comp, Level, Expr)

#define NETCX_WPP_FUNC_NT(Pre, Post, Comp, Level, Expr, ...) \
    Pre(Comp, Level, Expr) NETCX_WPP_REPORT_STATUS(Expr, nt__wpp); NETCX_WPP_MESSAGE(__VA_ARGS__) Post(Comp, Level, Expr)

#define NETCX_WPP_FUNC_NDIS(Pre, Post, Comp, Level, Expr, ...) \
    Pre(Comp, Level, Expr) NETCX_WPP_REPORT_STATUS(Expr, ndis__wpp); NETCX_WPP_MESSAGE(__VA_ARGS__) Post(Comp, Level, Expr)

#define NETCX_WPP_FUNC2(Pre, Post, Comp, Level, Code, Cond, ...) \
    Pre(Comp, Level, Code, Cond) NETCX_WPP_REPORT(Cond); NETCX_WPP_MESSAGE(__VA_ARGS__) Post(Comp, Level, Code, Cond)

#ifdef WPP_COMPNAME_LEVEL_PTR1_PRE

/* NetAdapterCx flavor, see NxTrace.hpp */

#define CX_RETURN_MSG(...) \
    do { NETCX_WPP_MESSAGE(__VA_ARGS__) WPP_RETURN_COMP_LEVEL_POST(FLAG_GENERAL, TRACE_LEVEL_INFORMATION) } while (0)

#define CX_RETURN_STATUS_SUCCESS_MSG(...) \
    do { NETCX_WPP_MESSAGE(__VA_ARGS__) WPP_RETURN_STATUS_SUCCESS_COMP_LEVEL_POST(FLAG_GENERAL, TRACE_LEVEL_INFORMATION) } while (0)

#define CX_RETURN_IF_NOT_NT_SUCCESS_MSG(NtExpr, ...) \
    NETCX_WPP_FUNC_NT(WPP_COMPNAME_LEVEL_NTEXPR_PRE, WPP_COMPNAME_LEVEL_NTEXPR_POST, FLAG_ERROR, TRACE_LEVEL_ERROR, NtExpr, __VA_ARGS__)

#define CX_LOG_IF_NOT_NT_SUCCESS_MSG(NtExpr, ...) \
    NETCX_WPP_FUNC_NT(WPP_COMPNAME_LEVEL_NTEXPR2_PRE, WPP_COMPNAME_LEVEL_NTEXPR2_POST, FLAG_ERROR, TRACE_LEVEL_WARNING, NtExpr, __VA_ARGS__)

#define CX_RETURN_IF_NOT_NT_SUCCESS(NtExpr) \
    NETCX_WPP_FUNC_NT(WPP_COMPNAME_LEVEL_NTEXPR3_PRE, WPP_COMPNAME_LEVEL_NTEXPR3_POST, FLAG_ERROR, TRACE_LEVEL_ERROR, NtExpr, "")

#define CX_RETURN_NDIS_STATUS_IF_NOT_STATUS_SUCCESS(NtExpr) \
    NETCX_WPP_FUNC_NT(WPP_COMPNAME_LEVEL_NTEXPR4_PRE, WPP_COMPNAME_LEVEL_NTEXPR4_POST, FLAG_ERROR, TRACE_LEVEL_ERROR, NtExpr, "")

#define CX_RETURN_NTSTATUS_IF_NOT_NDIS_STATUS_SUCCESS(NdisExpr) \
    NETCX_WPP_FUNC_NDIS(WPP_COMPNAME_LEVEL_NDISEXPR_PRE, WPP_COMPNAME_LEVEL_NDISEXPR_POST, FLAG_ERROR, TRACE_LEVEL_ERROR, NdisExpr, "")

#define CX_RETURN_NTSTATUS_IF(NtCode, Condition) \
    NETCX_WPP_FUNC2(WPP_COMPNAME_LEVEL_NTCODE_CNDTN_PRE, WPP_COMPNAME_LEVEL_NTCODE_CNDTN_POST, FLAG_ERROR, TRACE_LEVEL_ERROR, NtCode, Condition, "")

#define CX_RETURN_NTSTATUS_IF_MSG(NtCode, Condition, ...) \
    NETCX_WPP_FUNC2(WPP_COMPNAME_LEVEL_NTCODE1_CNDTN1_PRE, WPP_COMPNAME_LEVEL_NTCODE1_CNDTN1_POST, FLAG_ERROR, TRACE_LEVEL_ERROR, NtCode, Condition, __VA_ARGS__)

#define CX_WARNING_RETURN_NTSTATUS_IF_MSG(NtCode, Condition, ...) \
    NETCX_WPP_FUNC2(WPP_COMPNAME_LEVEL_NTCODE2_CNDTN2_PRE, WPP_COMPNAME_LEVEL_NTCODE2_CNDTN2_POST, FLAG_ERROR, TRACE_LEVEL_WARNING, NtCode, Condition, __VA_ARGS__)

#define CX_RETURN_NULL_IF_NOT_NT_SUCCESS(NtExpr) \
    NETCX_WPP_FUNC_NT(WPP_COMPNAME_LEVEL_NTEXPR5_PRE, WPP_COMPNAME_LEVEL_NTEXPR5_POST, FLAG_ERROR, TRACE_LEVEL_ERROR, NtExpr, "")

#define CX_RETURN_NULL_IF_NOT_NT_SUCCESS_MSG(NtExpr, ...) \
    NETCX_WPP_FUNC_NT(WPP_COMPNAME_LEVEL_NTEXPR6_PRE, WPP_COMPNAME_LEVEL_NTEXPR6_POST, FLAG_ERROR, TRACE_LEVEL_ERROR, NtExpr, __VA_ARGS__)

#define CX_RETURN_VOID_IF_NOT_NT_SUCCESS_MSG(NtExpr, ...) \
    NETCX_WPP_FUNC_NT(WPP_COMPNAME_LEVEL_NTEXPR7_PRE, WPP_COMPNAME_LEVEL_NTEXPR7_POST, FLAG_ERROR, TRACE_LEVEL_WARNING, NtExpr, __VA_ARGS__)

#define CX_RETURN_IF_NULL(Ptr, ...) \
    NETCX_WPP_FUNC(WPP_COMPNAME_LEVEL_PTR1_PRE, WPP_COMPNAME_LEVEL_PTR1_POST, FLAG_GENERAL, TRACE_LEVEL_WARNING, Ptr, "")

#else

/* Execution context flavor, see ec trace.hpp */

#define RETURN_IF_NOT_SUCCESS(NtExpr) \
    NETCX_WPP_FUNC_NT(WPP_COMPNAME_LEVEL_NTEXPR_PRE, WPP_COMPNAME_LEVEL_NTEXPR_POST, FLAG_GENERAL, TRACE_LEVEL_ERROR, NtExpr, "")

#define LOG_IF_NOT_NT_SUCCESS_MSG(NtExpr, ...) \
    NETCX_WPP_FUNC_NT(WPP_COMPNAME_LEVEL_NTEXPR2_PRE, WPP_COMPNAME_LEVEL_NTEXPR2_POST, FLAG_GENERAL, TRACE_LEVEL_WARNING, NtExpr, __VA_ARGS__)

#define RETURN_NTSTATUS_IF_MSG(NtCode, Condition, ...) \
    NETCX_WPP_FUNC2(WPP_COMPNAME_LEVEL_NTCODE1_CNDTN1_PRE, WPP_COMPNAME_LEVEL_NTCODE1_CNDTN1_POST, FLAG_GENERAL, TRACE_LEVEL_ERROR, NtCode, Condition, __VA_ARGS__)

#endif
