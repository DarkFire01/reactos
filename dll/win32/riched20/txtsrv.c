/*
 * RichEdit - functions and interfaces around CreateTextServices
 *
 * Copyright 2005, 2006, Maarten Lankhorst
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

#define COBJMACROS

#include "editor.h"
#include "ole2.h"
#include "oleauto.h"
#include "richole.h"
#include "tom.h"
#include "imm.h"
#include "textserv.h"
#include "wine/debug.h"
#include "editstr.h"
#include "riched20.h"
#include <d2d1.h>

WINE_DEFAULT_DEBUG_CHANNEL(richedit);

static inline struct text_services *impl_from_IUnknown( IUnknown *iface )
{
    return CONTAINING_RECORD( iface, struct text_services, IUnknown_inner );
}

static HRESULT WINAPI ITextServicesImpl_QueryInterface( IUnknown *iface, REFIID iid, void **obj )
{
    struct text_services *services = impl_from_IUnknown( iface );

    TRACE( "(%p)->(%s, %p)\n", iface, debugstr_guid( iid ), obj );

    if (IsEqualIID( iid, &IID_IUnknown )) *obj = &services->IUnknown_inner;
    else if (IsEqualIID( iid, &IID_ITextServices ) || IsEqualIID( iid, &IID_ITextServices2 ))
        *obj = &services->ITextServices_iface;
    else if (IsEqualIID(iid, &TextMarksId))
        *obj = &services->Marks;
    else if (IsEqualIID( iid, &IID_IRichEditOle )) *obj= &services->IRichEditOle_iface;
    else if (IsEqualIID( iid, &IID_IDispatch ) ||
             IsEqualIID( iid, &IID_ITextDocument ) ||
             IsEqualIID( iid, &IID_ITextDocument2Old )) *obj = &services->ITextDocument2Old_iface;
    else
    {
        *obj = NULL;
        FIXME( "Unknown interface: %s\n", debugstr_guid( iid ) );
        return E_NOINTERFACE;
    }

    IUnknown_AddRef( (IUnknown *)*obj );
    return S_OK;
}

static ULONG WINAPI ITextServicesImpl_AddRef(IUnknown *iface)
{
    struct text_services *services = impl_from_IUnknown( iface );
    LONG ref = InterlockedIncrement( &services->ref );

    TRACE( "(%p) ref = %ld\n", services, ref );

    return ref;
}

static ULONG WINAPI ITextServicesImpl_Release(IUnknown *iface)
{
    struct text_services *services = impl_from_IUnknown( iface );
    LONG ref = InterlockedDecrement( &services->ref );

    TRACE( "(%p) ref = %ld\n", services, ref );

    if (!ref)
    {
        DestroyTextMarks(&services->Marks);
        richole_release_children( services );
        ME_DestroyEditor( services->editor );
        free( services );
    }
    return ref;
}

static const IUnknownVtbl textservices_inner_vtbl =
{
   ITextServicesImpl_QueryInterface,
   ITextServicesImpl_AddRef,
   ITextServicesImpl_Release
};

static inline struct text_services *impl_from_ITextServices( ITextServices *iface )
{
    return CONTAINING_RECORD( iface, struct text_services, ITextServices_iface );
}

static HRESULT WINAPI fnTextSrv_QueryInterface( ITextServices *iface, REFIID iid, void **obj )
{
    struct text_services *services = impl_from_ITextServices( iface );
    return IUnknown_QueryInterface( services->outer_unk, iid, obj );
}

static ULONG WINAPI fnTextSrv_AddRef(ITextServices *iface)
{
    struct text_services *services = impl_from_ITextServices( iface );
    return IUnknown_AddRef( services->outer_unk );
}

static ULONG WINAPI fnTextSrv_Release(ITextServices *iface)
{
    struct text_services *services = impl_from_ITextServices( iface );
    return IUnknown_Release( services->outer_unk );
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxSendMessage,20)
HRESULT __thiscall fnTextSrv_TxSendMessage( ITextServices *iface, UINT msg, WPARAM wparam,
                                                            LPARAM lparam, LRESULT *result )
{
    struct text_services *services = impl_from_ITextServices( iface );
    HRESULT hr;
    LRESULT res;

    res = editor_handle_message( services->editor, msg, wparam, lparam, &hr );
    if (result) *result = res;
    return hr;
}

static HRESULT update_client_rect( struct text_services *services, const RECT *client )
{
    RECT rect;
    HRESULT hr;

    if (!client)
    {
        if (!services->editor->in_place_active) return E_INVALIDARG;
        hr = ITextHost_TxGetClientRect( services->editor->texthost, &rect );
        if (FAILED( hr )) return hr;
    }
    else rect = *client;

    rect.left += services->editor->selofs;

    if (EqualRect( &rect, &services->editor->rcFormat )) return S_FALSE;
    services->editor->rcFormat = rect;
    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxDraw,52)
HRESULT __thiscall fnTextSrv_TxDraw( ITextServices *iface, DWORD aspect, LONG index, void *aspect_info,
                                                     DVTARGETDEVICE *td, HDC draw, HDC target,
                                                     const RECTL *bounds, const RECTL *mf_bounds, RECT *update,
                                                     BOOL (CALLBACK *continue_fn)(DWORD), DWORD continue_param,
                                                     LONG view_id )
{
    struct text_services *services = impl_from_ITextServices( iface );
    HRESULT hr;
    HDC dc = draw;
    BOOL rewrap = FALSE;

    TRACE( "%p: aspect %ld, %ld, %p, %p, draw %p, target %p, bounds %s, mf_bounds %s, update %s, %p, %ld, view %ld\n",
           services, aspect, index, aspect_info, td, draw, target, wine_dbgstr_rect( (RECT *)bounds ),
           wine_dbgstr_rect( (RECT *)mf_bounds ), wine_dbgstr_rect( update ), continue_fn, continue_param, view_id );

    if (aspect != DVASPECT_CONTENT || aspect_info || td || target || mf_bounds || continue_fn )
        FIXME( "Many arguments are ignored\n" );

    if (view_id == TXTVIEW_ACTIVE && services->editor->freeze_count) return E_UNEXPECTED;

#ifdef __REACTOS__
    editor_query_selbar( services->editor );
#endif

    hr = update_client_rect( services, (RECT *)bounds );
    if (FAILED( hr )) return hr;
    if (hr == S_OK) rewrap = TRUE;

    if (!dc && services->editor->in_place_active)
        dc = ITextHost_TxGetDC( services->editor->texthost );
    if (!dc) return E_FAIL;

    if (rewrap)
        editor_mark_rewrap_all( services->editor );
    wrap_marked_paras_dc( services->editor, dc, FALSE );

    if (!services->editor->bEmulateVersion10 || services->editor->nEventMask & ENM_UPDATE)
        ITextHost_TxNotify( services->editor->texthost, EN_UPDATE, NULL );

    editor_draw( services->editor, dc, update );

#ifdef __REACTOS__
    /* The caret follows the view when the host moved it */
    if (rewrap && services->editor->bHaveFocus) update_caret( services->editor );
#endif

    if (!draw) ITextHost_TxReleaseDC( services->editor->texthost, dc );
    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxGetHScroll,24)
HRESULT __thiscall fnTextSrv_TxGetHScroll( ITextServices *iface, LONG *min_pos, LONG *max_pos, LONG *pos,
                                                           LONG *page, BOOL *enabled )
{
    struct text_services *services = impl_from_ITextServices( iface );

    if (min_pos) *min_pos = services->editor->horz_si.nMin;
    if (max_pos) *max_pos = services->editor->horz_si.nMax;
    if (pos) *pos = services->editor->horz_si.nPos;
    if (page) *page = services->editor->horz_si.nPage;
    if (enabled) *enabled = services->editor->horz_sb_enabled;
    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxGetVScroll,24)
HRESULT __thiscall fnTextSrv_TxGetVScroll( ITextServices *iface, LONG *min_pos, LONG *max_pos, LONG *pos,
                                                           LONG *page, BOOL *enabled )
{
    struct text_services *services = impl_from_ITextServices( iface );

    if (min_pos) *min_pos = services->editor->vert_si.nMin;
    if (max_pos) *max_pos = services->editor->vert_si.nMax;
    if (pos) *pos = services->editor->vert_si.nPos;
    if (page) *page = services->editor->vert_si.nPage;
    if (enabled) *enabled = services->editor->vert_sb_enabled;
    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_OnTxSetCursor,40)
HRESULT __thiscall fnTextSrv_OnTxSetCursor( ITextServices *iface, DWORD aspect, LONG index,
                                                            void *aspect_info, DVTARGETDEVICE *td, HDC draw,
                                                            HDC target, const RECT *client, INT x, INT y )
{
    struct text_services *services = impl_from_ITextServices( iface );

    TRACE( "%p: %ld, %ld, %p, %p, draw %p target %p client %s pos (%d, %d)\n", services, aspect, index, aspect_info, td, draw,
           target, wine_dbgstr_rect( client ), x, y );

    if (aspect != DVASPECT_CONTENT || index || aspect_info || td || draw || target || client)
        FIXME( "Ignoring most params\n" );

#ifdef __REACTOS__
    editor_query_selbar( services->editor );
#endif
    link_notify( services->editor, WM_SETCURSOR, 0, MAKELPARAM( x, y ) );
    editor_set_cursor( services->editor, x, y );
    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxQueryHitPoint,44)
HRESULT __thiscall fnTextSrv_TxQueryHitPoint(ITextServices *iface, DWORD dwDrawAspect, LONG lindex,
                                                             void *pvAspect, DVTARGETDEVICE *ptd, HDC hdcDraw,
                                                             HDC hicTargetDev, LPCRECT lprcClient, INT x, INT y,
                                                             DWORD *pHitResult)
{
    struct text_services *services = impl_from_ITextServices( iface );

    FIXME( "%p: STUB\n", services );
    return E_NOTIMPL;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_OnTxInPlaceActivate,8)
HRESULT __thiscall fnTextSrv_OnTxInPlaceActivate( ITextServices *iface, const RECT *client )
{
    struct text_services *services = impl_from_ITextServices( iface );
    HRESULT hr;
    BOOL old_active = services->editor->in_place_active;

    TRACE( "%p: %s\n", services, wine_dbgstr_rect( client ) );

    services->editor->in_place_active = TRUE;
    hr = update_client_rect( services, client );
    if (FAILED( hr ))
    {
        services->editor->in_place_active = old_active;
        return hr;
    }
    ME_RewrapRepaint( services->editor );
    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_OnTxInPlaceDeactivate,4)
HRESULT __thiscall fnTextSrv_OnTxInPlaceDeactivate(ITextServices *iface)
{
    struct text_services *services = impl_from_ITextServices( iface );

    TRACE( "%p\n", services );
    services->editor->in_place_active = FALSE;
    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_OnTxUIActivate,4)
HRESULT __thiscall fnTextSrv_OnTxUIActivate(ITextServices *iface)
{
    struct text_services *services = impl_from_ITextServices( iface );

#ifdef __REACTOS__
    /* Windows has nothing to do here and reports success */
    TRACE( "%p\n", services );
    return S_OK;
#else
    FIXME( "%p: STUB\n", services );
    return E_NOTIMPL;
#endif
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_OnTxUIDeactivate,4)
HRESULT __thiscall fnTextSrv_OnTxUIDeactivate(ITextServices *iface)
{
    struct text_services *services = impl_from_ITextServices( iface );

#ifdef __REACTOS__
    TRACE( "%p\n", services );
    return S_OK;
#else
    FIXME( "%p: STUB\n", services );
    return E_NOTIMPL;
#endif
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxGetText,8)
HRESULT __thiscall fnTextSrv_TxGetText( ITextServices *iface, BSTR *text )
{
    struct text_services *services = impl_from_ITextServices( iface );
    int length;

    length = ME_GetTextLength( services->editor );
    if (length)
    {
        ME_Cursor start;
        BSTR bstr;
        bstr = SysAllocStringByteLen( NULL, length * sizeof(WCHAR) );
        if (bstr == NULL) return E_OUTOFMEMORY;

        cursor_from_char_ofs( services->editor, 0, &start );
        ME_GetTextW( services->editor, bstr, length, &start, INT_MAX, FALSE, FALSE );
        *text = bstr;
    }
#ifdef __REACTOS__
    /* Windows hands out an empty string, not NULL, for an empty control */
    else
    {
        *text = SysAllocStringLen( NULL, 0 );
        if (!*text) return E_OUTOFMEMORY;
    }
#else
    else *text = NULL;
#endif

    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxSetText,8)
HRESULT __thiscall fnTextSrv_TxSetText( ITextServices *iface, const WCHAR *text )
{
    struct text_services *services = impl_from_ITextServices( iface );
    ME_Cursor cursor;
#ifdef __REACTOS__
    DWORD event_mask = services->editor->nEventMask;

    /* Windows does not report a change when an empty control is set to empty text */
    if (!ME_GetTextLength( services->editor ) && (!text || !*text))
        services->editor->nEventMask &= ~ENM_CHANGE;
#endif

    ME_SetCursorToStart( services->editor, &cursor );
    ME_InternalDeleteText( services->editor, &cursor, ME_GetTextLength( services->editor ), FALSE );
    if (text) ME_InsertTextFromCursor( services->editor, 0, text, -1, services->editor->pBuffer->pDefaultStyle );
    set_selection_cursors( services->editor, 0, 0);
    services->editor->nModifyStep = 0;
    OleFlushClipboard();
    ME_EmptyUndoStack( services->editor );
    ME_UpdateRepaint( services->editor, FALSE );
#ifdef __REACTOS__
    services->editor->nEventMask = event_mask;
#endif

    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxGetCurTargetX,8)
HRESULT __thiscall fnTextSrv_TxGetCurTargetX(ITextServices *iface, LONG *x)
{
    struct text_services *services = impl_from_ITextServices( iface );
#ifdef __REACTOS__
    int caret_x, caret_y, height;

    TRACE( "%p, %p\n", services, x );

    if (!x) return E_INVALIDARG;

    /* The caret's horizontal position in client coordinates */
    cursor_coords( services->editor, &services->editor->pCursors[0], &caret_x, &caret_y, &height );
    *x = caret_x;
    return S_OK;
#else
    FIXME( "%p: STUB\n", services );
    return E_NOTIMPL;
#endif
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxGetBaseLinePos,8)
HRESULT __thiscall fnTextSrv_TxGetBaseLinePos(ITextServices *iface, LONG *x)
{
    struct text_services *services = impl_from_ITextServices( iface );

    FIXME( "%p: STUB\n", services );
    return E_NOTIMPL;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxGetNaturalSize,36)
HRESULT __thiscall fnTextSrv_TxGetNaturalSize( ITextServices *iface, DWORD aspect, HDC draw,
                                                               HDC target, DVTARGETDEVICE *td, DWORD mode,
                                                               const SIZEL *extent, LONG *width, LONG *height )
{
    struct text_services *services = impl_from_ITextServices( iface );
    RECT rect;
    HDC dc = draw;
    BOOL rewrap = FALSE;
    HRESULT hr;

    TRACE( "%p: aspect %ld, draw %p, target %p, td %p, mode %08lx, extent %s, *width %ld, *height %ld\n", services,
           aspect, draw, target, td, mode, wine_dbgstr_point( (POINT *)extent ), *width, *height );

    if (aspect != DVASPECT_CONTENT || target || td || mode != TXTNS_FITTOCONTENT )
        FIXME( "Many arguments are ignored\n" );

    SetRect( &rect, 0, 0, *width, *height );

    hr = update_client_rect( services, &rect );
    if (FAILED( hr )) return hr;
    if (hr == S_OK) rewrap = TRUE;

    if (!dc && services->editor->in_place_active)
        dc = ITextHost_TxGetDC( services->editor->texthost );
    if (!dc) return E_FAIL;

    if (rewrap)
        editor_mark_rewrap_all( services->editor );
    wrap_marked_paras_dc( services->editor, dc, FALSE );

    *width = services->editor->nTotalWidth;
    *height = services->editor->nTotalLength;

    if (!draw) ITextHost_TxReleaseDC( services->editor->texthost, dc );
    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxGetDropTarget,8)
HRESULT __thiscall fnTextSrv_TxGetDropTarget(ITextServices *iface, IDropTarget **ppDropTarget)
{
    struct text_services *services = impl_from_ITextServices( iface );

    FIXME( "%p: STUB\n", services );
    return E_NOTIMPL;
}

#ifdef __REACTOS__
/* Picks up the host's new default formats, text mode, back style and length limit */
static
BOOL
host_props_changed(
    _In_ ME_TextEditor *editor,
    _In_ DWORD mask,
    _In_ DWORD bits)
{
    BOOL changed = FALSE;
    HRESULT hr;

    if (mask & TXTBIT_RICHTEXT)
    {
        int mode = (bits & TXTBIT_RICHTEXT) ? TM_RICHTEXT : TM_PLAINTEXT;

        /* Like EM_SETTEXTMODE this only works while the control is empty */
        if (!(editor->mode & mode))
            editor_handle_message( editor, EM_SETTEXTMODE, mode, 0, &hr );
    }

    if (mask & TXTBIT_CHARFORMATCHANGE)
    {
        const CHARFORMATW *host_cf;
        CHARFORMAT2W cf;

        if (ITextHost_TxGetCharFormat( editor->texthost, &host_cf ) == S_OK)
        {
            ZeroMemory( &cf, sizeof(cf) );
            cf.cbSize = sizeof(cf);
            if (cfany_to_cf2w( &cf, (const CHARFORMAT2W *)host_cf ))
            {
                ME_SetDefaultCharFormat( editor, &cf );
                changed = TRUE;
            }
        }
    }

    if (mask & TXTBIT_PARAFORMATCHANGE)
    {
        const PARAFORMAT *host_pf;
        ME_Paragraph *para;

        if (ITextHost_TxGetParaFormat( editor->texthost, &host_pf ) == S_OK &&
            (host_pf->dwMask & PFM_ALIGNMENT))
        {
            for (para = editor_first_para( editor ); para_next( para ); para = para_next( para ))
            {
                para->fmt.wAlignment = host_pf->wAlignment;
                para_mark_rewrap( editor, para );
            }
            changed = TRUE;
        }
    }

    if (mask & TXTBIT_BACKSTYLECHANGE)
    {
        ITextHost_TxGetBackStyle( editor->texthost, &editor->back_style );
        changed = TRUE;
    }

    if (mask & TXTBIT_MAXLENGTHCHANGE)
    {
        DWORD length;

        if (SUCCEEDED( ITextHost_TxGetMaxLength( editor->texthost, &length ) ))
            editor->nTextLimit = (length > INT_MAX) ? INT_MAX : (int)length;
    }

    return changed;
}
#endif

DEFINE_THISCALL_WRAPPER(fnTextSrv_OnTxPropertyBitsChange,12)
HRESULT __thiscall fnTextSrv_OnTxPropertyBitsChange( ITextServices *iface, DWORD mask, DWORD bits )
{
    struct text_services *services = impl_from_ITextServices( iface );
    DWORD scrollbars;
    HRESULT hr;
    BOOL repaint = FALSE;
#ifdef __REACTOS__
    BOOL moved = FALSE;
#endif

    TRACE( "%p, mask %08lx, bits %08lx\n", services, mask, bits );

    services->editor->props = (services->editor->props & ~mask) | (bits & mask);
    if (mask & (TXTBIT_WORDWRAP | TXTBIT_MULTILINE))
        services->editor->bWordWrap = (services->editor->props & TXTBIT_WORDWRAP) && (services->editor->props & TXTBIT_MULTILINE);

    if (mask & TXTBIT_SCROLLBARCHANGE)
    {
        hr = ITextHost_TxGetScrollBars( services->editor->texthost, &scrollbars );
        if (SUCCEEDED( hr ))
        {
            if ((services->editor->scrollbars ^ scrollbars) & WS_HSCROLL)
                ITextHost_TxShowScrollBar( services->editor->texthost, SB_HORZ, (scrollbars & WS_HSCROLL) &&
                                           services->editor->nTotalWidth > services->editor->sizeWindow.cx );
            if ((services->editor->scrollbars ^ scrollbars) & WS_VSCROLL)
                ITextHost_TxShowScrollBar( services->editor->texthost, SB_VERT, (scrollbars & WS_VSCROLL) &&
                                           services->editor->nTotalLength > services->editor->sizeWindow.cy );
            services->editor->scrollbars = scrollbars;
        }
    }

    if ((mask & TXTBIT_HIDESELECTION) && !services->editor->bHaveFocus) ME_InvalidateSelection( services->editor );

    if (mask & TXTBIT_SELBARCHANGE)
    {
        LONG width;

        hr = ITextHost_TxGetSelectionBarWidth( services->editor->texthost, &width );
        if (hr == S_OK)
        {
            ITextHost_TxInvalidateRect( services->editor->texthost, &services->editor->rcFormat, TRUE );
            services->editor->rcFormat.left -= services->editor->selofs;
            services->editor->selofs = width ? SELECTIONBAR_WIDTH : 0; /* FIXME: convert from HIMETRIC */
            services->editor->rcFormat.left += services->editor->selofs;
            repaint = TRUE;
        }
    }

    if (mask & TXTBIT_CLIENTRECTCHANGE)
    {
        hr = update_client_rect( services, NULL );
        if (SUCCEEDED( hr )) repaint = TRUE;
#ifdef __REACTOS__
        if (hr == S_OK) moved = TRUE;
#endif
    }

    if (mask & TXTBIT_USEPASSWORD)
    {
        if (bits & TXTBIT_USEPASSWORD) ITextHost_TxGetPasswordChar( services->editor->texthost, &services->editor->password_char );
        else services->editor->password_char = 0;
        repaint = TRUE;
    }

#ifdef __REACTOS__
    if (host_props_changed( services->editor, mask, bits ))
    {
        /* Windows repaints the whole view after a format change from the host */
        ITextHost_TxInvalidateRect( services->editor->texthost, NULL, FALSE );
        repaint = TRUE;
    }
#endif

    if (repaint) ME_RewrapRepaint( services->editor );
#ifdef __REACTOS__
    if (moved && services->editor->bHaveFocus) update_caret( services->editor );
#endif

    return S_OK;
}

DEFINE_THISCALL_WRAPPER(fnTextSrv_TxGetCachedSize,12)
HRESULT __thiscall fnTextSrv_TxGetCachedSize(ITextServices *iface, DWORD *pdwWidth, DWORD *pdwHeight)
{
    struct text_services *services = impl_from_ITextServices( iface );

    FIXME( "%p: STUB\n", services );
    return E_NOTIMPL;
}

#ifdef __ASM_USE_THISCALL_WRAPPER

#define STDCALL(func) (void *) __stdcall_ ## func
#ifdef _MSC_VER
#define DEFINE_STDCALL_WRAPPER(num,func) \
    __declspec(naked) HRESULT __stdcall_##func(void) \
    { \
        __asm pop eax \
        __asm pop ecx \
        __asm push eax \
        __asm mov eax, [ecx] \
        __asm jmp dword ptr [eax + 4*num] \
    }
#else /* _MSC_VER */
#define DEFINE_STDCALL_WRAPPER(num,func) \
   extern HRESULT __stdcall_ ## func(void); \
   __ASM_GLOBAL_FUNC(__stdcall_ ## func, \
                   "popl %eax\n\t" \
                   "popl %ecx\n\t" \
                   "pushl %eax\n\t" \
                   "movl (%ecx), %eax\n\t" \
                   "jmp *(4*(" #num "))(%eax)" )
#endif /* _MSC_VER */

DEFINE_STDCALL_WRAPPER(3, ITextServices_TxSendMessage)
DEFINE_STDCALL_WRAPPER(4, ITextServices_TxDraw)
DEFINE_STDCALL_WRAPPER(5, ITextServices_TxGetHScroll)
DEFINE_STDCALL_WRAPPER(6, ITextServices_TxGetVScroll)
DEFINE_STDCALL_WRAPPER(7, ITextServices_OnTxSetCursor)
DEFINE_STDCALL_WRAPPER(8, ITextServices_TxQueryHitPoint)
DEFINE_STDCALL_WRAPPER(9, ITextServices_OnTxInPlaceActivate)
DEFINE_STDCALL_WRAPPER(10, ITextServices_OnTxInPlaceDeactivate)
DEFINE_STDCALL_WRAPPER(11, ITextServices_OnTxUIActivate)
DEFINE_STDCALL_WRAPPER(12, ITextServices_OnTxUIDeactivate)
DEFINE_STDCALL_WRAPPER(13, ITextServices_TxGetText)
DEFINE_STDCALL_WRAPPER(14, ITextServices_TxSetText)
DEFINE_STDCALL_WRAPPER(15, ITextServices_TxGetCurTargetX)
DEFINE_STDCALL_WRAPPER(16, ITextServices_TxGetBaseLinePos)
DEFINE_STDCALL_WRAPPER(17, ITextServices_TxGetNaturalSize)
DEFINE_STDCALL_WRAPPER(18, ITextServices_TxGetDropTarget)
DEFINE_STDCALL_WRAPPER(19, ITextServices_OnTxPropertyBitsChange)
DEFINE_STDCALL_WRAPPER(20, ITextServices_TxGetCachedSize)

const ITextServicesVtbl text_services_stdcall_vtbl =
{
    NULL,
    NULL,
    NULL,
    STDCALL(ITextServices_TxSendMessage),
    STDCALL(ITextServices_TxDraw),
    STDCALL(ITextServices_TxGetHScroll),
    STDCALL(ITextServices_TxGetVScroll),
    STDCALL(ITextServices_OnTxSetCursor),
    STDCALL(ITextServices_TxQueryHitPoint),
    STDCALL(ITextServices_OnTxInPlaceActivate),
    STDCALL(ITextServices_OnTxInPlaceDeactivate),
    STDCALL(ITextServices_OnTxUIActivate),
    STDCALL(ITextServices_OnTxUIDeactivate),
    STDCALL(ITextServices_TxGetText),
    STDCALL(ITextServices_TxSetText),
    STDCALL(ITextServices_TxGetCurTargetX),
    STDCALL(ITextServices_TxGetBaseLinePos),
    STDCALL(ITextServices_TxGetNaturalSize),
    STDCALL(ITextServices_TxGetDropTarget),
    STDCALL(ITextServices_OnTxPropertyBitsChange),
    STDCALL(ITextServices_TxGetCachedSize),
};

#endif /* __ASM_USE_THISCALL_WRAPPER */

DEFINE_THISCALL_WRAPPER(TextGetNaturalSize2,40)
HRESULT
__thiscall
TextGetNaturalSize2(
    _In_ ITextServices *Text,
    _In_ DWORD Aspect,
    _In_opt_ HDC Draw,
    _In_opt_ HDC Target,
    _In_opt_ DVTARGETDEVICE *Device,
    _In_ DWORD Mode,
    _In_ const SIZEL *Extent,
    _Inout_ LONG *Width,
    _Inout_ LONG *Height,
    _Out_ LONG *Ascent)
{
    ME_TextEditor *Editor = impl_from_ITextServices(Text)->editor;
    ME_Row *Row;
    HRESULT Status;

    if (!Extent || !Width || !Height || !Ascent)
        return E_POINTER;
    *Ascent = 0;
    Status = fnTextSrv_TxGetNaturalSize(Text, Aspect, Draw, Target, Device, Mode, Extent, Width, Height);
    if (FAILED(Status))
        return Status;
    Row = para_first_row(editor_first_para(Editor));
    if (Row)
        *Ascent = Row->nBaseline;
    return Status;
}

/* Draw only the dirty area when the target cannot supply a GDI surface. */
static
HRESULT
DrawTextBitmap(
    _In_ ITextServices *Text,
    _In_ ID2D1RenderTarget *Target,
    _In_ const RECTL *Bounds,
    _In_opt_ const RECT *Update,
    _In_ LONG View)
{
    ME_TextEditor *Editor = impl_from_ITextServices(Text)->editor;
    D2D1_BITMAP_PROPERTIES Properties = {{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED}, 96, 96};
    BITMAPINFO Info = {0};
    ID2D1Bitmap *Bitmap;
    D2D1_RECT_F Dest;
    D2D1_SIZE_U Size;
    RECT Area = {Bounds->left, Bounds->top, Bounds->right, Bounds->bottom};
    HGDIOBJ Previous;
    HBITMAP Dib;
    HDC Dc;
    DWORD *Pixels;
    SIZE_T Count, Index;
    HRESULT Status = E_OUTOFMEMORY;

    if (IsRectEmpty(&Area) || (Update && !IntersectRect(&Area, &Area, Update)))
        return S_OK;
    Size.width = (UINT32)Area.right - (UINT32)Area.left;
    Size.height = (UINT32)Area.bottom - (UINT32)Area.top;
    if (Size.width > MAXLONG / sizeof(*Pixels) || Size.height > MAXLONG / (Size.width * sizeof(*Pixels)))
        return E_INVALIDARG;

    Dc = CreateCompatibleDC(NULL);
    if (!Dc)
        return E_OUTOFMEMORY;
    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = Size.width;
    Info.bmiHeader.biHeight = -(LONG)Size.height;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    Dib = CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, (void **)&Pixels, NULL, 0);
    if (!Dib)
        goto Cleanup;
    Previous = SelectObject(Dc, Dib);
    if (!Previous)
        goto Cleanup;

    Count = (SIZE_T)Size.width * Size.height;
    memset(Pixels, 0xff, Count * sizeof(*Pixels));
    SetWindowOrgEx(Dc, Area.left, Area.top, NULL);
    Status = fnTextSrv_TxDraw(Text, DVASPECT_CONTENT, -1, NULL, NULL, Dc, NULL,
                              Bounds, NULL, &Area, NULL, 0, View);
    GdiFlush();
    SelectObject(Dc, Previous);
    if (FAILED(Status))
        goto Cleanup;

    /* GDI clears the reserved byte of the pixels it paints. */
    for (Index = 0; Index < Count; ++Index)
    {
        if (Editor->back_style == TXTBACK_TRANSPARENT && Pixels[Index] == 0xffffffff)
            Pixels[Index] = 0;
        else
            Pixels[Index] |= 0xff000000;
    }
    Status = ID2D1RenderTarget_CreateBitmap(Target, Size, Pixels, Size.width * sizeof(*Pixels),
                                            &Properties, &Bitmap);
    if (SUCCEEDED(Status))
    {
        Dest.left = (FLOAT)Area.left;
        Dest.top = (FLOAT)Area.top;
        Dest.right = (FLOAT)Area.right;
        Dest.bottom = (FLOAT)Area.bottom;
        ID2D1RenderTarget_DrawBitmap(Target, Bitmap, &Dest, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, NULL);
        ID2D1Bitmap_Release(Bitmap);
    }

Cleanup:
    if (Dib)
        DeleteObject(Dib);
    DeleteDC(Dc);
    return Status;
}

DEFINE_THISCALL_WRAPPER(TextDrawD2D,20)
HRESULT
__thiscall
TextDrawD2D(
    _In_ ITextServices *Text,
    _In_ ID2D1RenderTarget *Target,
    _In_ const RECTL *Bounds,
    _In_opt_ RECT *Update,
    _In_ LONG View)
{
    static const IID InteropId = {0xe0db51c3, 0x6f77, 0x4bae, {0xb3, 0xd5, 0xe4, 0x75, 0x09, 0xb3, 0x58, 0x38}};
    ID2D1GdiInteropRenderTarget *Interop;
    HRESULT Status;
    HDC Dc;

    if (!Target || !Bounds)
        return E_POINTER;
    Status = ID2D1RenderTarget_QueryInterface(Target, &InteropId, (void **)&Interop);
    if (Status == E_NOINTERFACE)
        return DrawTextBitmap(Text, Target, Bounds, Update, View);
    if (FAILED(Status))
        return Status;
    Status = ID2D1GdiInteropRenderTarget_GetDC(Interop, D2D1_DC_INITIALIZE_MODE_COPY, &Dc);
    if (Status == D2DERR_TARGET_NOT_GDI_COMPATIBLE || Status == E_NOTIMPL)
    {
        ID2D1GdiInteropRenderTarget_Release(Interop);
        return DrawTextBitmap(Text, Target, Bounds, Update, View);
    }
    if (SUCCEEDED(Status))
    {
        HRESULT Draw = fnTextSrv_TxDraw(Text, DVASPECT_CONTENT, -1, NULL, NULL, Dc, NULL,
                                        Bounds, NULL, Update, NULL, 0, View);
        Status = ID2D1GdiInteropRenderTarget_ReleaseDC(Interop, Update);
        if (FAILED(Draw))
            Status = Draw;
    }
    ID2D1GdiInteropRenderTarget_Release(Interop);
    return Status;
}

static const struct
{
    ITextServicesVtbl Base;
    HRESULT (__thiscall *GetSize)(ITextServices *, DWORD, HDC, HDC, DVTARGETDEVICE *, DWORD,
                                  const SIZEL *, LONG *, LONG *, LONG *);
    HRESULT (__thiscall *Draw)(ITextServices *, ID2D1RenderTarget *, const RECTL *, RECT *, LONG);
} textservices_vtbl =
{
  {
    fnTextSrv_QueryInterface,
    fnTextSrv_AddRef,
    fnTextSrv_Release,
    THISCALL(fnTextSrv_TxSendMessage),
    THISCALL(fnTextSrv_TxDraw),
    THISCALL(fnTextSrv_TxGetHScroll),
    THISCALL(fnTextSrv_TxGetVScroll),
    THISCALL(fnTextSrv_OnTxSetCursor),
    THISCALL(fnTextSrv_TxQueryHitPoint),
    THISCALL(fnTextSrv_OnTxInPlaceActivate),
    THISCALL(fnTextSrv_OnTxInPlaceDeactivate),
    THISCALL(fnTextSrv_OnTxUIActivate),
    THISCALL(fnTextSrv_OnTxUIDeactivate),
    THISCALL(fnTextSrv_TxGetText),
    THISCALL(fnTextSrv_TxSetText),
    THISCALL(fnTextSrv_TxGetCurTargetX),
    THISCALL(fnTextSrv_TxGetBaseLinePos),
    THISCALL(fnTextSrv_TxGetNaturalSize),
    THISCALL(fnTextSrv_TxGetDropTarget),
    THISCALL(fnTextSrv_OnTxPropertyBitsChange),
    THISCALL(fnTextSrv_TxGetCachedSize)
  },
    THISCALL(TextGetNaturalSize2),
    THISCALL(TextDrawD2D)
};

HRESULT create_text_services( IUnknown *outer, ITextHost *text_host, IUnknown **unk, BOOL emulate_10 )
{
    struct text_services *services;

    TRACE( "%p %p --> %p\n", outer, text_host, unk );
    if (text_host == NULL) return E_POINTER;

    services = malloc( sizeof(*services) );
    if (services == NULL) return E_OUTOFMEMORY;
    services->ref = 1;
    services->shutdown = FALSE;
    services->IUnknown_inner.lpVtbl = &textservices_inner_vtbl;
    services->ITextServices_iface.lpVtbl = &textservices_vtbl.Base;
    services->IRichEditOle_iface.lpVtbl = &re_ole_vtbl;
    services->ITextDocument2Old_iface.lpVtbl = &text_doc2old_vtbl;
    services->editor = ME_MakeEditor( text_host, emulate_10 );
    services->editor->richole = &services->IRichEditOle_iface;

    if (outer) services->outer_unk = outer;
    else services->outer_unk = &services->IUnknown_inner;

    services->text_selection = NULL;
    list_init( &services->rangelist );
    list_init( &services->clientsites );
    InitializeTextMarks(&services->Marks);

    *unk = &services->IUnknown_inner;
    return S_OK;
}

/* A successful shutdown consumes one caller reference, even through another interface. */
HRESULT
WINAPI
RosShutdownTextServices(
    _In_ IUnknown *Object)
{
    ITextServices *Text;
    struct text_services *Services;
    HRESULT Status = E_INVALIDARG;

    if (!Object || FAILED(IUnknown_QueryInterface(Object, &IID_ITextServices, (void **)&Text)))
        return E_INVALIDARG;
    if (Text->lpVtbl == &textservices_vtbl.Base)
    {
        Services = impl_from_ITextServices(Text);
        if (!InterlockedExchange(&Services->shutdown, TRUE))
        {
            IUnknown_Release(Object);
            Status = S_OK;
        }
    }
    ITextServices_Release(Text);
    return Status;
}

/******************************************************************
 *        CreateTextServices (RICHED20.4)
 */
HRESULT WINAPI CreateTextServices( IUnknown *outer, ITextHost *text_host, IUnknown **unk )
{
#ifdef __REACTOS__
    HRESULT hr = create_text_services( outer, text_host, unk, FALSE );

    /* A windowless host sets the length limit, as on Windows */
    if (SUCCEEDED( hr ))
        host_props_changed( impl_from_IUnknown( *unk )->editor, TXTBIT_MAXLENGTHCHANGE, 0 );
    return hr;
#else
    return create_text_services( outer, text_host, unk, FALSE );
#endif
}
