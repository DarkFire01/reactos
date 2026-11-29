/*
 * PROJECT:     ReactOS C++ Standard Library for system components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Error code names of the VC11 library, the throw helpers come from msvcp_win
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stddef.h>
#include <sal.h>

typedef struct _MSVCP_ERROR_NAME
{
    int Code;
    const char *Name;
} MSVCP_ERROR_NAME;

/* errno values, used by generic_category */
static const MSVCP_ERROR_NAME MsvcpGenericErrors[] =
{
    { 102, "address family not supported" },
    { 100, "address in use" },
    { 101, "address not available" },
    { 113, "already connected" },
    { 7, "argument list too long" },
    { 33, "argument out of domain" },
    { 14, "bad address" },
    { 9, "bad file descriptor" },
    { 104, "bad message" },
    { 32, "broken pipe" },
    { 106, "connection aborted" },
    { 103, "connection already in progress" },
    { 107, "connection refused" },
    { 108, "connection reset" },
    { 18, "cross device link" },
    { 109, "destination address required" },
    { 16, "device or resource busy" },
    { 41, "directory not empty" },
    { 8, "executable format error" },
    { 17, "file exists" },
    { 27, "file too large" },
    { 38, "filename too long" },
    { 40, "function not supported" },
    { 110, "host unreachable" },
    { 111, "identifier removed" },
    { 42, "illegal byte sequence" },
    { 25, "inappropriate io control operation" },
    { 4, "interrupted" },
    { 22, "invalid argument" },
    { 29, "invalid seek" },
    { 5, "io error" },
    { 21, "is a directory" },
    { 115, "message size" },
    { 116, "network down" },
    { 117, "network reset" },
    { 118, "network unreachable" },
    { 119, "no buffer space" },
    { 10, "no child process" },
    { 121, "no link" },
    { 39, "no lock available" },
    { 120, "no message available" },
    { 122, "no message" },
    { 123, "no protocol option" },
    { 28, "no space on device" },
    { 124, "no stream resources" },
    { 6, "no such device or address" },
    { 19, "no such device" },
    { 2, "no such file or directory" },
    { 3, "no such process" },
    { 20, "not a directory" },
    { 128, "not a socket" },
    { 125, "not a stream" },
    { 126, "not connected" },
    { 12, "not enough memory" },
    { 129, "not supported" },
    { 105, "operation canceled" },
    { 112, "operation in progress" },
    { 1, "operation not permitted" },
    { 130, "operation not supported" },
    { 140, "operation would block" },
    { 133, "owner dead" },
    { 13, "permission denied" },
    { 134, "protocol error" },
    { 135, "protocol not supported" },
    { 30, "read only file system" },
    { 36, "resource deadlock would occur" },
    { 11, "resource unavailable try again" },
    { 34, "result out of range" },
    { 127, "state not recoverable" },
    { 137, "stream timeout" },
    { 139, "text file busy" },
    { 138, "timed out" },
    { 23, "too many files open in system" },
    { 24, "too many files open" },
    { 31, "too many links" },
    { 114, "too many symbolic link levels" },
    { 132, "value too large" },
    { 136, "wrong protocol type" },
    { 0, NULL }
};

/* Win32 error codes, used by system_category */
static const MSVCP_ERROR_NAME MsvcpSystemErrors[] =
{
    { 5, "permission denied" },
    { 183, "file exists" },
    { 20, "no such device" },
    { 111, "filename too long" },
    { 170, "device or resource busy" },
    { 142, "device or resource busy" },
    { 82, "permission denied" },
    { 1011, "io error" },
    { 1012, "io error" },
    { 1013, "io error" },
    { 16, "permission denied" },
    { 55, "no such device" },
    { 2404, "device or resource busy" },
    { 145, "directory not empty" },
    { 267, "invalid argument" },
    { 112, "no space on device" },
    { 80, "file exists" },
    { 2, "no such file or directory" },
    { 39, "no space on device" },
    { 12, "permission denied" },
    { 15, "no such device" },
    { 1, "function not supported" },
    { 6, "invalid argument" },
    { 123, "invalid argument" },
    { 33, "no lock available" },
    { 212, "no lock available" },
    { 131, "invalid argument" },
    { 998, "permission denied" },
    { 8, "not enough memory" },
    { 21, "resource unavailable try again" },
    { 17, "cross device link" },
    { 110, "io error" },
    { 2401, "device or resource busy" },
    { 995, "operation canceled" },
    { 14, "not enough memory" },
    { 3, "no such file or directory" },
    { 30, "io error" },
    { 1237, "resource unavailable try again" },
    { 25, "io error" },
    { 32, "permission denied" },
    { 4, "too many files open" },
    { 29, "io error" },
    { 19, "permission denied" },
    { 10013, "permission_denied" },
    { 10048, "address_in_use" },
    { 10049, "address_not_available" },
    { 10047, "address_family_not_supported" },
    { 10037, "connection_already_in_progress" },
    { 10009, "bad_file_descriptor" },
    { 10053, "connection_aborted" },
    { 10061, "connection_refused" },
    { 10054, "connection_reset" },
    { 10039, "destination_address_required" },
    { 10014, "bad_address" },
    { 10065, "host_unreachable" },
    { 10036, "operation_in_progress" },
    { 10004, "interrupted" },
    { 10022, "invalid_argument" },
    { 10056, "already_connected" },
    { 10024, "too_many_files_open" },
    { 10040, "message_size" },
    { 10063, "filename_too_long" },
    { 10050, "network_down" },
    { 10052, "network_reset" },
    { 10051, "network_unreachable" },
    { 10055, "no_buffer_space" },
    { 10042, "no_protocol_option" },
    { 10057, "not_connected" },
    { 10038, "not_a_socket" },
    { 10045, "operation_not_supported" },
    { 10043, "protocol_not_supported" },
    { 10041, "wrong_protocol_type" },
    { 10060, "timed_out" },
    { 10035, "operation_would_block" },
    { 0, NULL }
};

static
const char *
MsvcpFindName(
    _In_ const MSVCP_ERROR_NAME *Table,
    _In_ int Code)
{
    for (; Table->Name; Table++)
    {
        if (Table->Code == Code)
            return Table->Name;
    }

    return NULL;
}

/**
 * @brief Names an errno value, NULL for one the library does not know.
 */
const char *
__cdecl
MsvcpSyserrorMap(
    _In_ int Code)
{
    return MsvcpFindName(MsvcpGenericErrors, Code);
}

/**
 * @brief Names the errno condition a Win32 error code stands for, NULL for one the library does not map.
 */
const char *
__cdecl
MsvcpWinerrorMap(
    _In_ int Code)
{
    return MsvcpFindName(MsvcpSystemErrors, Code);
}
