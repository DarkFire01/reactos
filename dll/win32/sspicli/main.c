/*
 * Copyright 2016 Hans Leidekker for CodeWeavers
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdlib.h>

#include "windef.h"
#include "winbase.h"
#include "rpc.h"
#include "sspi.h"
#include "wincred.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(sspicli);

/***********************************************************************
 *		SspiPrepareForCredWrite (SECUR32.0)
 */
SECURITY_STATUS SEC_ENTRY SspiPrepareForCredWrite( PSEC_WINNT_AUTH_IDENTITY_OPAQUE opaque_id,
    PCWSTR target, PULONG type, PCWSTR *targetname, PCWSTR *username, PUCHAR *blob, PULONG size )
{
    PCWSTR user = NULL, domain = NULL, pass = NULL;
    WCHAR *str, *str2;
    UCHAR *password;
    SECURITY_STATUS status;
    ULONG len, len_user, len_domain, len_pass;

    FIXME( "%p %s %p %p %p %p %p\n", opaque_id, debugstr_w(target), type, targetname, username,
           blob, size );

    /* The identity may be in any of its forms, so read it through the encoder */
    status = SspiEncodeAuthIdentityAsStrings( opaque_id, &user, &domain, &pass );
    if (status != SEC_E_OK) return status;

    len_user = user ? lstrlenW( user ) : 0;
    len_domain = domain ? lstrlenW( domain ) : 0;
    len_pass = pass ? lstrlenW( pass ) : 0;

    if (len_domain)
    {
        len = (len_domain + len_user + 2) * sizeof(WCHAR);
        if (!(str = LocalAlloc( LMEM_FIXED, len ))) goto oom;
        memcpy( str, domain, len_domain * sizeof(WCHAR) );
        str[len_domain] = '\\';
        memcpy( str + len_domain + 1, user, len_user * sizeof(WCHAR) );
        str[len_domain + 1 + len_user] = 0;
    }
    else
    {
        len = (len_user + 1) * sizeof(WCHAR);
        if (!(str = LocalAlloc( LMEM_FIXED, len ))) goto oom;
        if (len_user) memcpy( str, user, len_user * sizeof(WCHAR) );
        str[len_user] = 0;
    }

    len = (lstrlenW( target ? target : str ) + 1) * sizeof(WCHAR);
    if (!(str2 = LocalAlloc( LMEM_FIXED, len )))
    {
        LocalFree( str );
        goto oom;
    }
    memcpy( str2, target ? target : str, len );

    len = len_pass * sizeof(WCHAR);
    if (!(password = LocalAlloc( LMEM_FIXED, len ? len : 1 )))
    {
        LocalFree( str );
        LocalFree( str2 );
        goto oom;
    }
    if (len) memcpy( password, pass, len );

    *type = CRED_TYPE_DOMAIN_PASSWORD;
    *username = str;
    *targetname = str2;
    *blob = password;
    *size = len;
    status = SEC_E_OK;
    goto done;

oom:
    status = SEC_E_INSUFFICIENT_MEMORY;
done:
    if (pass) SecureZeroMemory( (void *)pass, len_pass * sizeof(WCHAR) );
    SspiLocalFree( (void *)user );
    SspiLocalFree( (void *)domain );
    SspiLocalFree( (void *)pass );
    return status;
}
