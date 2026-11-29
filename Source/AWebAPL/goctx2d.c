/*
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright 2026 amigazen project
 *
 * goctx2d.c - HTML Canvas 2D via expression.library ExprSurface (AWebGo host)
 *
 * One ExprSurface + DrawPort + ExprPath per live context.  Missing
 * expression.library → GoCtx2DInit fails and QJS leaves getContext null.
 */

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/libraries.h>
#include <graphics/gfx.h>
#include <graphics/rastport.h>
#include <graphics/gfxmacros.h>

#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/expression.h>

#include <string.h>

#include "/Go/go_ctx2d.h"
#include "goctx2d.h"

/* Libcall pragmas resolve ExpressionBase from this translation unit. */
struct Library *ExpressionBase = NULL;

#define GO_CTX2D_MAX  16

struct GoCtx2D {
    struct ExprSurface *gc_Surf;
    struct DrawPort    *gc_Dp;
    struct ExprPath    *gc_Path;
    LONG                gc_W;
    LONG                gc_H;
    ULONG               gc_NodeId;
    ULONG               gc_FillRgb;   /* 0x00RRGGBB */
    ULONG               gc_StrokeRgb;
    LONG                gc_LineWidth; /* 16.16 */
};

static struct GoCtx2D *g_slots[GO_CTX2D_MAX];
static int             g_nslots = 0;
static int             g_refcount = 0;
static struct BitMap  *g_friend = NULL;

static BOOL
gctx_open_lib(void)
{
    if (ExpressionBase != NULL)
        return TRUE;
    ExpressionBase = OpenLibrary(EXPRESSIONNAME, EXPRESSIONVERSION);
    if (ExpressionBase == NULL)
        return FALSE;
    return TRUE;
}

static void
gctx_apply_fill(struct GoCtx2D *c)
{
    if (c == NULL || c->gc_Dp == NULL)
        return;
    ExprSetRGB(c->gc_Dp, c->gc_FillRgb);
}

static void
gctx_apply_stroke(struct GoCtx2D *c)
{
    if (c == NULL || c->gc_Dp == NULL)
        return;
    ExprSetRGB(c->gc_Dp, c->gc_StrokeRgb);
    ExprSetLineWidth(c->gc_Dp, c->gc_LineWidth);
}

static BOOL
gctx_make_surface(struct GoCtx2D *c, LONG w, LONG h)
{
    struct ExprSurface *surf;
    struct DrawPort *dp;
    struct ExprPath *path;

    if (c == NULL || w < 1 || h < 1)
        return FALSE;

    if (g_friend != NULL) {
        surf = ExprCreateSurface(
            EP_Width, (ULONG)w,
            EP_Height, (ULONG)h,
            EP_FriendBitMap, (ULONG)g_friend,
            TAG_DONE);
    } else {
        surf = ExprCreateSurface(
            EP_Width, (ULONG)w,
            EP_Height, (ULONG)h,
            EP_Depth, 8UL,
            TAG_DONE);
    }
    if (surf == NULL)
        return FALSE;

    dp = ExprSurfaceDrawPort(surf);
    if (dp == NULL) {
        ExprDestroySurface(surf);
        return FALSE;
    }

    path = ExprCreatePath();
    if (path == NULL) {
        ExprDestroySurface(surf);
        return FALSE;
    }

    if (c->gc_Path != NULL)
        ExprDestroyPath(c->gc_Path);
    if (c->gc_Surf != NULL)
        ExprDestroySurface(c->gc_Surf);

    c->gc_Surf = surf;
    c->gc_Dp = dp;
    c->gc_Path = path;
    c->gc_W = w;
    c->gc_H = h;

    /* Transparent-black default is not representable on opaque BitMaps;
     * clear to white so undrawn areas match a typical document page. */
    ExprSetRGB(dp, 0x00FFFFFFUL);
    ExprFillRect(dp, EXPR_FROM_INT(0), EXPR_FROM_INT(0),
                 EXPR_FROM_INT(w), EXPR_FROM_INT(h));
    return TRUE;
}

static void
gctx_free_one(struct GoCtx2D *c)
{
    int i;

    if (c == NULL)
        return;
    if (c->gc_Path != NULL) {
        ExprDestroyPath(c->gc_Path);
        c->gc_Path = NULL;
    }
    if (c->gc_Surf != NULL) {
        ExprDestroySurface(c->gc_Surf);
        c->gc_Surf = NULL;
        c->gc_Dp = NULL;
    }
    for (i = 0; i < g_nslots; i++) {
        if (g_slots[i] == c) {
            g_slots[i] = g_slots[g_nslots - 1];
            g_slots[g_nslots - 1] = NULL;
            g_nslots--;
            break;
        }
    }
    FreeVec(c);
}

/* ---- GoCtx2DFns ------------------------------------------------------- */

static BOOL
gctx_fn_open(void)
{
    return gctx_open_lib();
}

static void
gctx_fn_close(void)
{
    /* Refcount handled by GoCtx2DExit. */
}

static void
gctx_fn_set_friend(void *friend_bm)
{
    g_friend = (struct BitMap *)friend_bm;
}

static GoCtx2D *
gctx_fn_create(LONG w_px, LONG h_px)
{
    struct GoCtx2D *c;

    if (!gctx_open_lib())
        return NULL;
    if (g_nslots >= GO_CTX2D_MAX)
        return NULL;
    if (w_px < 1)
        w_px = 300;
    if (h_px < 1)
        h_px = 150;
    if (w_px > 4096)
        w_px = 4096;
    if (h_px > 4096)
        h_px = 4096;

    c = (struct GoCtx2D *)AllocVec(sizeof(*c), MEMF_PUBLIC | MEMF_CLEAR);
    if (c == NULL)
        return NULL;
    c->gc_FillRgb = 0x00000000UL;
    c->gc_StrokeRgb = 0x00000000UL;
    c->gc_LineWidth = EXPR_FROM_INT(1);

    if (!gctx_make_surface(c, w_px, h_px)) {
        FreeVec(c);
        return NULL;
    }
    g_slots[g_nslots++] = c;
    return c;
}

static void
gctx_fn_destroy(GoCtx2D *c)
{
    gctx_free_one(c);
}

static BOOL
gctx_fn_resize(GoCtx2D *c, LONG w_px, LONG h_px)
{
    if (c == NULL)
        return FALSE;
    if (w_px < 1)
        w_px = 1;
    if (h_px < 1)
        h_px = 1;
    if (w_px > 4096)
        w_px = 4096;
    if (h_px > 4096)
        h_px = 4096;
    if (c->gc_W == w_px && c->gc_H == h_px)
        return TRUE;
    return gctx_make_surface(c, w_px, h_px);
}

static void
gctx_fn_set_node_id(GoCtx2D *c, ULONG node_id)
{
    if (c != NULL)
        c->gc_NodeId = node_id;
}

static ULONG
gctx_fn_get_node_id(GoCtx2D *c)
{
    return (c != NULL) ? c->gc_NodeId : 0;
}

static GoCtx2D *
gctx_fn_find_by_node(ULONG node_id)
{
    int i;

    if (node_id == 0)
        return NULL;
    for (i = 0; i < g_nslots; i++) {
        if (g_slots[i] != NULL && g_slots[i]->gc_NodeId == node_id)
            return g_slots[i];
    }
    return NULL;
}

static LONG
gctx_fn_width(GoCtx2D *c)
{
    return (c != NULL) ? c->gc_W : 0;
}

static LONG
gctx_fn_height(GoCtx2D *c)
{
    return (c != NULL) ? c->gc_H : 0;
}

static void *
gctx_fn_bitmap(GoCtx2D *c)
{
    ULONG bm;

    if (c == NULL || c->gc_Surf == NULL)
        return NULL;
    bm = 0;
    /* 0 = success (EXPR ok); non-zero is EXPR_ERR_*. */
    if (ExprGetSurfaceAttr(c->gc_Surf, EX_BitMap, &bm) != 0)
        return NULL;
    return (void *)bm;
}

static void
gctx_fn_set_fill_rgb(GoCtx2D *c, ULONG rgb)
{
    if (c != NULL)
        c->gc_FillRgb = rgb & 0x00FFFFFFUL;
}

static void
gctx_fn_set_stroke_rgb(GoCtx2D *c, ULONG rgb)
{
    if (c != NULL)
        c->gc_StrokeRgb = rgb & 0x00FFFFFFUL;
}

static void
gctx_fn_set_line_width(GoCtx2D *c, LONG width_fx)
{
    if (c != NULL) {
        if (width_fx < 1)
            width_fx = EXPR_FROM_INT(1);
        c->gc_LineWidth = width_fx;
    }
}

static void
gctx_fn_fill_rect(GoCtx2D *c, LONG x, LONG y, LONG w, LONG h)
{
    if (c == NULL || c->gc_Dp == NULL)
        return;
    gctx_apply_fill(c);
    ExprFillRect(c->gc_Dp, x, y, w, h);
}

static void
gctx_fn_stroke_rect(GoCtx2D *c, LONG x, LONG y, LONG w, LONG h)
{
    if (c == NULL || c->gc_Dp == NULL)
        return;
    gctx_apply_stroke(c);
    ExprStrokeRect(c->gc_Dp, x, y, w, h);
}

static void
gctx_fn_clear_rect(GoCtx2D *c, LONG x, LONG y, LONG w, LONG h)
{
    if (c == NULL || c->gc_Dp == NULL)
        return;
    /* Opaque white stand-in for transparent clear (no alpha surface yet). */
    ExprSetRGB(c->gc_Dp, 0x00FFFFFFUL);
    ExprFillRect(c->gc_Dp, x, y, w, h);
}

static void
gctx_fn_begin_path(GoCtx2D *c)
{
    if (c == NULL || c->gc_Path == NULL)
        return;
    ExprPathClear(c->gc_Path);
}

static void
gctx_fn_close_path(GoCtx2D *c)
{
    if (c == NULL || c->gc_Path == NULL)
        return;
    ExprPathClose(c->gc_Path);
}

static void
gctx_fn_move_to(GoCtx2D *c, LONG x, LONG y)
{
    if (c == NULL || c->gc_Path == NULL)
        return;
    ExprPathMoveTo(c->gc_Path, x, y);
}

static void
gctx_fn_line_to(GoCtx2D *c, LONG x, LONG y)
{
    if (c == NULL || c->gc_Path == NULL)
        return;
    ExprPathLineTo(c->gc_Path, x, y);
}

static void
gctx_fn_curve_to(GoCtx2D *c, LONG x1, LONG y1, LONG x2, LONG y2,
                 LONG x3, LONG y3)
{
    if (c == NULL || c->gc_Path == NULL)
        return;
    ExprPathCurveTo(c->gc_Path, x1, y1, x2, y2, x3, y3);
}

static void
gctx_fn_fill(GoCtx2D *c)
{
    if (c == NULL || c->gc_Dp == NULL || c->gc_Path == NULL)
        return;
    gctx_apply_fill(c);
    ExprFillPath(c->gc_Dp, c->gc_Path);
}

static void
gctx_fn_stroke(GoCtx2D *c)
{
    if (c == NULL || c->gc_Dp == NULL || c->gc_Path == NULL)
        return;
    gctx_apply_stroke(c);
    ExprStrokePath(c->gc_Dp, c->gc_Path);
}

static void
gctx_fn_save(GoCtx2D *c)
{
    if (c == NULL || c->gc_Dp == NULL)
        return;
    (void)ExprSave(c->gc_Dp);
}

static void
gctx_fn_restore(GoCtx2D *c)
{
    if (c == NULL || c->gc_Dp == NULL)
        return;
    (void)ExprRestore(c->gc_Dp);
}

static void
gctx_fn_translate(GoCtx2D *c, LONG dx, LONG dy)
{
    if (c == NULL || c->gc_Dp == NULL)
        return;
    ExprTranslate(c->gc_Dp, dx, dy);
}

static void
gctx_fn_scale(GoCtx2D *c, LONG sx, LONG sy)
{
    if (c == NULL || c->gc_Dp == NULL)
        return;
    ExprScale(c->gc_Dp, sx, sy);
}

static BOOL
gctx_fn_blit(GoCtx2D *c, void *rp, LONG dx, LONG dy, LONG dw, LONG dh)
{
    struct RastPort *dest;
    struct BitMap *bm;
    LONG sw, sh;

    if (c == NULL || rp == NULL || c->gc_Surf == NULL)
        return FALSE;
    dest = (struct RastPort *)rp;
    bm = (struct BitMap *)gctx_fn_bitmap(c);
    if (bm == NULL || dest->BitMap == NULL)
        return FALSE;

    sw = c->gc_W;
    sh = c->gc_H;
    if (sw < 1 || sh < 1 || dw < 1 || dh < 1)
        return FALSE;

    if (dw == sw && dh == sh) {
        BltBitMapRastPort(bm, 0, 0, dest, (WORD)dx, (WORD)dy,
                          (WORD)sw, (WORD)sh, 0xC0);
        return TRUE;
    }

    /* Nearest-neighbour scale via Expression into dest DrawPort. */
    {
        struct DrawPort *ddp;

        ddp = ExprCreateDrawPort(
            EP_RastPort, (ULONG)dest,
            EP_PenPolicy, EXPR_PEN_FIXED,
            EP_AAMode, EXPR_AA_OFF,
            TAG_DONE);
        if (ddp == NULL) {
            /* Fallback: unscaled clip blit of top-left. */
            BltBitMapRastPort(bm, 0, 0, dest, (WORD)dx, (WORD)dy,
                              (WORD)((sw < dw) ? sw : dw),
                              (WORD)((sh < dh) ? sh : dh), 0xC0);
            return TRUE;
        }
        ExprScaleSurface(ddp, c->gc_Surf,
                         EXPR_FROM_INT(dx), EXPR_FROM_INT(dy),
                         EXPR_FROM_INT(dw), EXPR_FROM_INT(dh));
        ExprDestroyDrawPort(ddp);
    }
    return TRUE;
}

static const GoCtx2DFns g_fns = {
    gctx_fn_open,
    gctx_fn_close,
    gctx_fn_set_friend,
    gctx_fn_create,
    gctx_fn_destroy,
    gctx_fn_resize,
    gctx_fn_set_node_id,
    gctx_fn_get_node_id,
    gctx_fn_find_by_node,
    gctx_fn_width,
    gctx_fn_height,
    gctx_fn_bitmap,
    gctx_fn_set_fill_rgb,
    gctx_fn_set_stroke_rgb,
    gctx_fn_set_line_width,
    gctx_fn_fill_rect,
    gctx_fn_stroke_rect,
    gctx_fn_clear_rect,
    gctx_fn_begin_path,
    gctx_fn_close_path,
    gctx_fn_move_to,
    gctx_fn_line_to,
    gctx_fn_curve_to,
    gctx_fn_fill,
    gctx_fn_stroke,
    gctx_fn_save,
    gctx_fn_restore,
    gctx_fn_translate,
    gctx_fn_scale,
    gctx_fn_blit,
    NULL /* to_data_url — Nami/goimg encodes; AWebAPL leaves absent */
};

BOOL GoCtx2DInit(void)
{
    if (g_refcount > 0) {
        g_refcount++;
        return TRUE;
    }
    if (!gctx_open_lib())
        return FALSE;
    GoSetCtx2DFns(&g_fns);
    g_refcount = 1;
    return TRUE;
}

void GoCtx2DExit(void)
{
    int i;

    if (g_refcount <= 0)
        return;
    g_refcount--;
    if (g_refcount > 0)
        return;

    for (i = g_nslots - 1; i >= 0; i--)
        gctx_free_one(g_slots[i]);
    g_nslots = 0;
    g_friend = NULL;
    GoSetCtx2DFns(NULL);

    if (ExpressionBase != NULL) {
        CloseLibrary(ExpressionBase);
        ExpressionBase = NULL;
    }
}
