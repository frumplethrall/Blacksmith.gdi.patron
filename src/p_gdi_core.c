/*
 * Blacksmith/patrons/patron_gdi/src/p_gdi_core.c
 * Sealed Pure-C23 Tier-1 Forge Subsystem "gdi.v1" (ID 40).
 *
 * Manages Win32 GDI surfaces backed by Option A Metal 4 textures via
 * "forge.resource.v1" (0 legacy TEX slots), supports dirty-rect partial updates,
 * Win32 bottom-up DIB conversion, opaque-alpha fixup, 2D SRCCOPY / SRCALPHA
 * blitting, and host present sink delivery (via "forge.display.v1" or host sink).
 *
 * ZERO mutable globals; ZERO Metal, Objective-C, AppKit, Win32, Vulkan, or Wine headers.
 */
#include "p_gdi_contract.h"
#include "p_gdi_selftest.h"
#include "bs_forge_runtime_contract.h"
#include "bs_bellows_mem_ops.h"
#include "bs_forge_display_contract.h"
#include "bs_forge_frame_contract.h"
#include "bs_forge_resource_contract.h"
#include "bs_forge_temper_contract.h"

#include "bs_bellows_lock.h"
#include <stdlib.h>
#include <string.h>

#define GDI_MAX_DIM 16384u

typedef struct p_gdi_surface {
    uint8_t   valid;
    uint32_t  hwnd;
    uint32_t  width;
    uint32_t  height;
    uint32_t  pitch;
    bs_tex_id tex_id;
    uint64_t  flush_count;
    uint8_t  *shadow;
} p_gdi_surface_t;

typedef struct p_gdi_ctx {
    bs_mem_t                             *host_mem;
    const bs_forge_display_service_v1_t  *disp_svc;
    const bs_forge_frame_service_v1_t    *frame_svc;
    const bs_forge_resource_service_v1_t *res_svc;
    const bs_forge_temper_service_v1_t   *temper_svc;
    bs_lock_t                             lock;
    p_gdi_present_cb_t                   present_cb;
    void                                 *present_ctx;
    uint64_t                              present_seq;
    p_gdi_surface_t                      surfaces[P_GDI_MAX_SURFACES];
    p_gdi_service_v1_t                   pub_svc;
    p_gdi_selftest_t                     selftest;
} p_gdi_ctx_t;

static int gdi_alloc_tex_locked(p_gdi_ctx_t *s, p_gdi_surface_t *sf, uint32_t w, uint32_t h) {
    if (!s->res_svc || !s->res_svc->res || !s->res_svc->vt || !s->res_svc->vt->create_tex) {
        return P_GDI_ERR_CORE;
    }
    uint64_t pitch64 = (uint64_t)w * 4ull;
    uint64_t total64 = pitch64 * (uint64_t)h;
    int dims_ok = (w > 0u && h > 0u && w <= GDI_MAX_DIM && h <= GDI_MAX_DIM);
    if (s->temper_svc && s->temper_svc->vt && s->temper_svc->vt->validate_tex_dims) {
        dims_ok = s->temper_svc->vt->validate_tex_dims(s->temper_svc->temper,
                                                       BS_TEMPER_TEX_DIM_2D, w, h, 1u);
    }
    uint64_t max_bytes = 256ull * 1024ull * 1024ull;
    if (s->temper_svc && s->temper_svc->vt && s->temper_svc->vt->clamp_buffer_bytes) {
        uint64_t clamped = s->temper_svc->vt->clamp_buffer_bytes(s->temper_svc->temper, max_bytes);
        if (clamped > 0ull && clamped < max_bytes) max_bytes = clamped;
    }
    if (!dims_ok || total64 == 0ull || total64 > max_bytes) {
        return P_GDI_ERR_INVALID;
    }
    uint8_t *shadow = (uint8_t *)bs_mem_host_calloc(s->host_mem, 1u, total64);
    if (!shadow) return P_GDI_ERR_NOMEM;

    bs_core_texture_desc_t td;
    (void)bs_mem_zero(s->host_mem, &td, sizeof(td));
    td.width        = w;
    td.height       = h;
    td.pixel_format = BS_CORE_FMT_BGRA8_UNORM;
    td.mip_levels   = 1u;
    td.sample_count = 1u;
    td.usage_flags  = 1u | 2u | 8u; /* ShaderRead | RenderTarget | CPUShared */

    bs_tex_id new_tid = s->res_svc->vt->create_tex(s->res_svc->res, &td);
    if (!BS_TEX_ID_IS_VALID(new_tid)) {
        bs_mem_host_free(s->host_mem, shadow);
        return P_GDI_ERR_CORE;
    }

    if (sf->valid && BS_TEX_ID_IS_VALID(sf->tex_id) && s->res_svc->vt->destroy_tex) {
        s->res_svc->vt->destroy_tex(s->res_svc->res, sf->tex_id, 0ull);
    }
    bs_mem_host_free(s->host_mem, sf->shadow);
    sf->shadow = shadow;
    sf->width  = w;
    sf->height = h;
    sf->pitch  = (uint32_t)pitch64;
    sf->tex_id = new_tid;
    return P_GDI_OK;
}

static int gdi_upload_locked(p_gdi_ctx_t *s, const p_gdi_surface_t *sf) {
    if (!s->res_svc || !s->res_svc->res || !s->res_svc->vt || !s->res_svc->vt->update_tex ||
        !BS_TEX_ID_IS_VALID(sf->tex_id)) {
        return P_GDI_ERR_CORE;
    }
    bs_core_upload_tex_desc_t ud;
    (void)bs_mem_zero(s->host_mem, &ud, sizeof(ud));
    ud.width         = sf->width;
    ud.height        = sf->height;
    ud.bytes_per_row = sf->pitch;
    ud.mip_level     = 0u;
    uint64_t total64 = (uint64_t)sf->pitch * (uint64_t)sf->height;
    if (total64 > (uint64_t)UINT32_MAX) return P_GDI_ERR_INVALID;
    return (s->res_svc->vt->update_tex(s->res_svc->res, sf->tex_id, &ud,
                                       sf->shadow, (uint32_t)total64) == BS_CORE_OK)
        ? P_GDI_OK : P_GDI_ERR_CORE;
}

static void gdi_copy_dirty_rows_locked(p_gdi_ctx_t *s, p_gdi_surface_t *sf,
                                       const p_gdi_flush_desc_t *fd,
                                       const uint8_t *src_base,
                                       uint32_t src_w, uint32_t src_h, uint64_t src_pitch64) {
    int32_t x0 = 0, y0 = 0;
    int32_t x1 = (int32_t)((sf->width < src_w) ? sf->width : src_w);
    int32_t y1 = (int32_t)((sf->height < src_h) ? sf->height : src_h);
    if (fd->dirty.right > fd->dirty.left && fd->dirty.bottom > fd->dirty.top) {
        if (fd->dirty.left   > x0) x0 = fd->dirty.left;
        if (fd->dirty.top    > y0) y0 = fd->dirty.top;
        if (fd->dirty.right  < x1) x1 = fd->dirty.right;
        if (fd->dirty.bottom < y1) y1 = fd->dirty.bottom;
    }
    if (x1 <= x0 || y1 <= y0) return;

    int bottom_up = (fd->flags & P_GDI_FLUSH_BOTTOM_UP) != 0u;
    int opaque_a  = (fd->flags & P_GDI_FLUSH_OPAQUE_ALPHA) != 0u;
    uint32_t row_px = (uint32_t)(x1 - x0);
    uint64_t row_bytes = (uint64_t)row_px * 4ull;
    for (int32_t y = y0; y < y1; y++) {
        uint32_t src_y = bottom_up ? (src_h - 1u - (uint32_t)y) : (uint32_t)y;
        const uint8_t *srow = src_base + (size_t)src_y * (size_t)src_pitch64 + (size_t)x0 * 4u;
        uint8_t *drow = sf->shadow + (size_t)y * (size_t)sf->pitch + (size_t)x0 * 4u;
        if (!opaque_a) {
            (void)bs_mem_copy(s->host_mem, drow, row_bytes, srow, row_bytes);
        } else {
            for (uint32_t px = 0u; px < row_px; px++) {
                uint32_t off = px * 4u;
                drow[off + 0u] = srow[off + 0u];
                drow[off + 1u] = srow[off + 1u];
                drow[off + 2u] = srow[off + 2u];
                drow[off + 3u] = 0xFFu;
            }
        }
    }
}

/* ---- Published Service v1 Methods ---- */

static void gdi_svc_set_present_sink(void *ctx, p_gdi_present_cb_t cb, void *sink_ctx) {
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)ctx;
    if (!s) return;
    bs_lock_lock(&s->lock);
    s->present_cb  = cb;
    s->present_ctx = sink_ctx;
    bs_lock_unlock(&s->lock);
}

static int gdi_svc_surface_create(void *ctx, uint32_t hwnd, uint32_t width, uint32_t height,
                                  uint32_t *out_surface_id) {
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)ctx;
    if (!s || !out_surface_id || width == 0u || height == 0u) return P_GDI_ERR_INVALID;

    bs_lock_lock(&s->lock);
    uint32_t free_idx = P_GDI_MAX_SURFACES;
    for (uint32_t i = 0u; i < P_GDI_MAX_SURFACES; i++) {
        if (!s->surfaces[i].valid) { free_idx = i; break; }
    }
    if (free_idx >= P_GDI_MAX_SURFACES) {
        bs_lock_unlock(&s->lock);
        return P_GDI_ERR_FULL;
    }

    p_gdi_surface_t *sf = &s->surfaces[free_idx];
    sf->tex_id      = (bs_tex_id){ 0ull };
    sf->hwnd        = hwnd;
    sf->flush_count = 0ull;
    int rc = gdi_alloc_tex_locked(s, sf, width, height);
    if (rc == P_GDI_OK) {
        sf->valid = 1u;
        *out_surface_id = free_idx + 1u;
    }
    bs_lock_unlock(&s->lock);
    return rc;
}

static int gdi_svc_surface_resize(void *ctx, uint32_t surface_id, uint32_t width, uint32_t height) {
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)ctx;
    if (!s || surface_id == 0u || surface_id > P_GDI_MAX_SURFACES || width == 0u || height == 0u) {
        return P_GDI_ERR_INVALID;
    }
    bs_lock_lock(&s->lock);
    p_gdi_surface_t *sf = &s->surfaces[surface_id - 1u];
    if (!sf->valid) {
        bs_lock_unlock(&s->lock);
        return P_GDI_ERR_NOENT;
    }
    int rc = gdi_alloc_tex_locked(s, sf, width, height);
    bs_lock_unlock(&s->lock);
    return rc;
}

static int gdi_svc_surface_flush(void *ctx, uint32_t surface_id, const p_gdi_flush_desc_t *desc,
                                 const void *bgra_pixels, uint32_t byte_len) {
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)ctx;
    if (!s || !bgra_pixels || byte_len == 0u || surface_id == 0u || surface_id > P_GDI_MAX_SURFACES) {
        return P_GDI_ERR_INVALID;
    }

    p_gdi_flush_desc_t fd;
    if (desc) fd = *desc;
    else (void)bs_mem_zero(s->host_mem, &fd, sizeof(fd));

    p_gdi_present_cb_t pres_cb  = NULL;
    void               *pres_ctx = NULL;
    uint8_t            *snap     = NULL;
    uint32_t            snap_w = 0u, snap_h = 0u, snap_pitch = 0u, snap_hwnd = 0u;
    bs_tex_id           pres_tid  = { 0ull };
    uint64_t            pres_seq  = 0ull;
    int                 do_core_present = 0;

    bs_lock_lock(&s->lock);
    p_gdi_surface_t *sf = &s->surfaces[surface_id - 1u];
    if (!sf->valid || !sf->shadow) {
        bs_lock_unlock(&s->lock);
        return P_GDI_ERR_NOENT;
    }

    uint32_t src_w       = fd.src_width  ? fd.src_width  : sf->width;
    uint32_t src_h       = fd.src_height ? fd.src_height : sf->height;
    uint64_t min_pitch64 = (uint64_t)src_w * 4ull;
    uint64_t src_pitch64 = fd.src_pitch ? (uint64_t)fd.src_pitch : min_pitch64;
    if (src_pitch64 < min_pitch64 || src_pitch64 > (uint64_t)byte_len ||
        (src_h > 0u && src_pitch64 > (uint64_t)byte_len / (uint64_t)src_h)) {
        bs_lock_unlock(&s->lock);
        return P_GDI_ERR_INVALID;
    }

    gdi_copy_dirty_rows_locked(s, sf, &fd, (const uint8_t *)bgra_pixels, src_w, src_h, src_pitch64);

    int rc = gdi_upload_locked(s, sf);
    if (rc == P_GDI_OK) {
        sf->flush_count++;
        if (fd.flags & P_GDI_FLUSH_PRESENT) {
            s->present_seq++;
            pres_seq = s->present_seq;
            pres_tid = sf->tex_id;
            if (s->present_cb) {
                size_t sz = (size_t)sf->pitch * (size_t)sf->height;
                snap = (uint8_t *)bs_mem_host_alloc(s->host_mem, (uint64_t)sz, 16u);
                if (snap) {
                    (void)bs_mem_copy(s->host_mem, snap, sz, sf->shadow, sz);
                    pres_cb    = s->present_cb;
                    pres_ctx   = s->present_ctx;
                    snap_w     = sf->width;
                    snap_h     = sf->height;
                    snap_pitch = sf->pitch;
                    snap_hwnd  = sf->hwnd;
                }
            } else {
                do_core_present = 1;
            }
        }
    }
    bs_lock_unlock(&s->lock);

    if (pres_cb && snap) {
        pres_cb(pres_ctx, surface_id, snap_hwnd, snap_w, snap_h, snap_pitch, snap);
        bs_mem_host_free(s->host_mem, snap);
    } else if (do_core_present && s->disp_svc &&
               s->disp_svc->vt->present_copy && s->disp_svc->vt->commit_encoders) {
        struct bs_core_cmd_enc *ce = (s->frame_svc && s->frame_svc->cmd &&
                                      s->frame_svc->vt && s->frame_svc->vt->enc_primary)
                                         ? s->frame_svc->vt->enc_primary(s->frame_svc->cmd) : NULL;
        s->disp_svc->vt->present_copy(s->disp_svc->display, ce, pres_tid, pres_seq);
        if (ce) s->disp_svc->vt->commit_encoders(s->disp_svc->display, &ce, 1u, pres_seq);
        else    s->disp_svc->vt->commit_encoders(s->disp_svc->display, NULL, 0u, pres_seq);
    }
    return rc;
}

static int gdi_svc_surface_blit(void *ctx, uint32_t dst_id, uint32_t src_id,
                                const p_gdi_blit_desc_t *desc) {
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)ctx;
    if (!s || !desc || dst_id == 0u || dst_id > P_GDI_MAX_SURFACES ||
        src_id == 0u || src_id > P_GDI_MAX_SURFACES) {
        return P_GDI_ERR_INVALID;
    }

    bs_lock_lock(&s->lock);
    p_gdi_surface_t *dst = &s->surfaces[dst_id - 1u];
    p_gdi_surface_t *src = &s->surfaces[src_id - 1u];
    if (!dst->valid || !src->valid || !dst->shadow || !src->shadow) {
        bs_lock_unlock(&s->lock);
        return P_GDI_ERR_NOENT;
    }

    int64_t dx = (int64_t)desc->dst_x, dy = (int64_t)desc->dst_y;
    int64_t sx = (int64_t)desc->src_x, sy = (int64_t)desc->src_y;
    int64_t bw = (int64_t)desc->width, bh = (int64_t)desc->height;

    if (dx < 0) { sx -= dx; bw += dx; dx = 0; }
    if (dy < 0) { sy -= dy; bh += dy; dy = 0; }
    if (sx < 0) { dx -= sx; bw += sx; sx = 0; }
    if (sy < 0) { dy -= sy; bh += sy; sy = 0; }
    if (dx + bw > (int64_t)dst->width)  bw = (int64_t)dst->width  - dx;
    if (dy + bh > (int64_t)dst->height) bh = (int64_t)dst->height - dy;
    if (sx + bw > (int64_t)src->width)  bw = (int64_t)src->width  - sx;
    if (sy + bh > (int64_t)src->height) bh = (int64_t)src->height - sy;

    int rc = P_GDI_OK;
    if (bw > 0 && bh > 0) {
        uint32_t ca = desc->const_alpha;
        int reverse_y = (dst == src && dy > sy);
        int reverse_x = (dst == src && dy == sy && dx > sx);
        for (int64_t row = 0; row < bh; row++) {
            int64_t r = reverse_y ? (bh - 1 - row) : row;
            const uint8_t *srow = src->shadow + (size_t)(sy + r) * (size_t)src->pitch + (size_t)sx * 4u;
            uint8_t       *drow = dst->shadow + (size_t)(dy + r) * (size_t)dst->pitch + (size_t)dx * 4u;
            if (desc->mode == P_GDI_BLIT_SRCCOPY) {
                (void)bs_mem_copy(s->host_mem, drow, (uint64_t)bw * 4ull, srow, (uint64_t)bw * 4ull);
            } else {
                for (int64_t col = 0; col < bw; col++) {
                    int64_t x = reverse_x ? (bw - 1 - col) : col;
                    size_t off = (size_t)x * 4u;
                    uint32_t sa  = ((uint32_t)srow[off + 3u] * ca + 127u) / 255u;
                    uint32_t inv = 255u - sa;
                    drow[off + 0u] = (uint8_t)(((uint32_t)srow[off + 0u] * sa + (uint32_t)drow[off + 0u] * inv + 127u) / 255u);
                    drow[off + 1u] = (uint8_t)(((uint32_t)srow[off + 1u] * sa + (uint32_t)drow[off + 1u] * inv + 127u) / 255u);
                    drow[off + 2u] = (uint8_t)(((uint32_t)srow[off + 2u] * sa + (uint32_t)drow[off + 2u] * inv + 127u) / 255u);
                    uint32_t out_a = sa + ((uint32_t)drow[off + 3u] * inv + 127u) / 255u;
                    drow[off + 3u] = (uint8_t)(out_a > 255u ? 255u : out_a);
                }
            }
        }
        rc = gdi_upload_locked(s, dst);
    }
    bs_lock_unlock(&s->lock);
    return rc;
}

static int gdi_svc_surface_destroy(void *ctx, uint32_t surface_id) {
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)ctx;
    if (!s || surface_id == 0u || surface_id > P_GDI_MAX_SURFACES) return P_GDI_ERR_INVALID;
    bs_lock_lock(&s->lock);
    p_gdi_surface_t *sf = &s->surfaces[surface_id - 1u];
    if (!sf->valid) {
        bs_lock_unlock(&s->lock);
        return P_GDI_ERR_NOENT;
    }
    if (BS_TEX_ID_IS_VALID(sf->tex_id) && s->res_svc && s->res_svc->res &&
        s->res_svc->vt && s->res_svc->vt->destroy_tex) {
        s->res_svc->vt->destroy_tex(s->res_svc->res, sf->tex_id, 0ull);
    }
    bs_mem_host_free(s->host_mem, sf->shadow);
    sf->shadow = NULL;
    sf->tex_id = (bs_tex_id){ 0ull };
    sf->valid  = 0u;
    sf->hwnd   = 0u;
    sf->width  = 0u;
    sf->height = 0u;
    sf->pitch  = 0u;
    bs_lock_unlock(&s->lock);
    return P_GDI_OK;
}

static int gdi_svc_surface_get_info(void *ctx, uint32_t surface_id, p_gdi_surface_info_t *out_info) {
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)ctx;
    if (!s || !out_info || surface_id == 0u || surface_id > P_GDI_MAX_SURFACES) {
        return P_GDI_ERR_INVALID;
    }
    bs_lock_lock(&s->lock);
    const p_gdi_surface_t *sf = &s->surfaces[surface_id - 1u];
    if (!sf->valid) {
        bs_lock_unlock(&s->lock);
        return P_GDI_ERR_NOENT;
    }
    out_info->surface_id  = surface_id;
    out_info->hwnd        = sf->hwnd;
    out_info->width       = sf->width;
    out_info->height      = sf->height;
    out_info->tex_id      = sf->tex_id;
    out_info->flush_count = sf->flush_count;
    bs_lock_unlock(&s->lock);
    return P_GDI_OK;
}

/* ---- Tier-1 Forge Subsystem ABI ---- */

static int gdi_init(const bs_forge_services_v1_t *svc, void **out_ctx) {
    if (!svc || !out_ctx) return BS_FORGE_ERR_INVALID;
    bs_mem_t *host_mem = NULL;
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)bs_mem_host_calloc(host_mem, 1u, sizeof(*s));
    if (!s) return BS_FORGE_ERR_NOMEM;
    s->host_mem  = host_mem;
    s->disp_svc  = bs_forge_lookup_display_v1(svc);
    s->frame_svc  = bs_forge_lookup_frame_v1(svc);
    s->res_svc    = bs_forge_lookup_resource_v1(svc);
    s->temper_svc = bs_forge_lookup_temper_v1(svc);
    s->lock       = (bs_lock_t)BS_LOCK_INIT;

    s->pub_svc.size             = (uint32_t)sizeof(s->pub_svc);
    s->pub_svc.abi_version      = BS_FORGE_ABI_VERSION;
    s->pub_svc.ctx              = s;
    s->pub_svc.set_present_sink = gdi_svc_set_present_sink;
    s->pub_svc.surface_create   = gdi_svc_surface_create;
    s->pub_svc.surface_resize   = gdi_svc_surface_resize;
    s->pub_svc.surface_flush    = gdi_svc_surface_flush;
    s->pub_svc.surface_blit     = gdi_svc_surface_blit;
    s->pub_svc.surface_destroy  = gdi_svc_surface_destroy;
    s->pub_svc.surface_get_info = gdi_svc_surface_get_info;

    if (svc->size >= (uint32_t)sizeof(bs_forge_services_v1_t) && svc->register_capability) {
        bs_cap_desc_v1_t cap = {
            (uint32_t)sizeof(bs_cap_desc_v1_t), BS_CAP_DOMAIN_DRIVER,
            "driver.gdi", "gdi.builtin.1.0", BS_CAP_VERSION(1u, 0u, 0u),
            BS_CAP_PRIO_BUILTIN, BS_FORGE_ABI_VERSION, 0u, &s->pub_svc
        };
        (void)svc->register_capability(svc->host_ctx, svc->self_service_id, &cap);
        p_gdi_selftest_register(&s->selftest, svc, &s->pub_svc, s->host_mem);
    }

    *out_ctx = s;
    return BS_FORGE_OK;
}

static void gdi_shutdown(void *ctx) {
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)ctx;
    if (!s) return;
    p_gdi_selftest_cleanup(&s->selftest);
    bs_lock_lock(&s->lock);
    for (uint32_t i = 0u; i < P_GDI_MAX_SURFACES; i++) {
        p_gdi_surface_t *sf = &s->surfaces[i];
        if (sf->valid && BS_TEX_ID_IS_VALID(sf->tex_id) && s->res_svc &&
            s->res_svc->res && s->res_svc->vt && s->res_svc->vt->destroy_tex) {
            s->res_svc->vt->destroy_tex(s->res_svc->res, sf->tex_id, 0ull);
        }
        bs_mem_host_free(s->host_mem, sf->shadow);
        sf->shadow = NULL;
        sf->tex_id = (bs_tex_id){ 0ull };
        sf->valid  = 0u;
    }
    bs_lock_unlock(&s->lock);
    bs_mem_host_free(s->host_mem, s);
}

static void *gdi_query_service(void *ctx, const char *service_name) {
    p_gdi_ctx_t *s = (p_gdi_ctx_t *)ctx;
    if (!s || !service_name) return NULL;
    if (strcmp(service_name, P_GDI_SERVICE_NAME) == 0) return &s->pub_svc;
    return NULL;
}

static const bs_forge_services_contract_v1_t k_gdi_abi = {
    (uint32_t)sizeof(bs_forge_services_contract_v1_t),
    BS_FORGE_ABI_VERSION,
    P_GDI_PATRON_ID,
    P_GDI_SERVICE_NAME,
    gdi_init,
    gdi_shutdown,
    NULL,
    NULL,
    gdi_query_service,
    BS_FORGE_PRIO_NORMAL,
    0u,
    "Blacksmith Win32 GDI Patron",
};

const bs_forge_services_contract_v1_t *p_gdi_get_contract_v1(void) {
    return &k_gdi_abi;
}
