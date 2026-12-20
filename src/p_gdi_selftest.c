/* gdi.patron/src/p_gdi_selftest.c — Renders rotating RGB triangle via real GDI surface_flush. */
#include "p_gdi_selftest.h"
#include <math.h>
#include <stdio.h>

static float gdi_edge(float ax, float ay, float bx, float by, float px, float py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

static void gdi_draw_tri(uint8_t *bgra, uint32_t w, uint32_t h, float phase) {
    float cx = (float)w * 0.5f, cy = (float)h * 0.5f, r = ((w < h) ? (float)w : (float)h) * 0.36f;
    float vx[3], vy[3];
    for (int i = 0; i < 3; i++) {
        float a = phase + (float)i * 2.0943951f - 1.5707963f;
        vx[i] = cx + cosf(a) * r; vy[i] = cy + sinf(a) * r;
    }
    float area = gdi_edge(vx[0], vy[0], vx[1], vy[1], vx[2], vy[2]);
    if (area == 0.0f) return;
    float inv = 1.0f / area;
    for (uint32_t y = 0u; y < h; y++) {
        uint8_t *row = bgra + (size_t)y * (size_t)w * 4u;
        float py = (float)y + 0.5f;
        for (uint32_t x = 0u; x < w; x++) {
            float px = (float)x + 0.5f;
            float w0 = gdi_edge(vx[1], vy[1], vx[2], vy[2], px, py) * inv;
            float w1 = gdi_edge(vx[2], vy[2], vx[0], vy[0], px, py) * inv;
            float w2 = gdi_edge(vx[0], vy[0], vx[1], vy[1], px, py) * inv;
            uint8_t *p = row + (size_t)x * 4u;
            if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                p[0] = (uint8_t)(w2 * 255.0f); p[1] = (uint8_t)(w1 * 255.0f);
                p[2] = (uint8_t)(w0 * 255.0f); p[3] = 0xFFu;
            } else {
                p[0] = 36u; p[1] = 24u; p[2] = 18u; p[3] = 0xFFu;
            }
        }
    }
}

void p_gdi_selftest_cleanup(void *vctx) {
    p_gdi_selftest_t *st = (p_gdi_selftest_t *)vctx;
    if (!st) return;
    if (st->surf_id && st->gdi && st->gdi->surface_destroy)
        (void)st->gdi->surface_destroy(st->gdi->ctx, st->surf_id);
    bs_mem_host_free(st->mem, st->bgra);
    st->surf_id = 0u; st->bgra = NULL; st->w = 0u; st->h = 0u;
}

static int gdi_st_render(void *vctx, const bs_selftest_gfx_frame_req_t *req, bs_tex_id *out_tex,
                         char *label, uint32_t lcap, char *detail, uint32_t dcap) {
    p_gdi_selftest_t *st = (p_gdi_selftest_t *)vctx;
    if (!st || !st->gdi || !req || !out_tex || !req->width || !req->height) return -1;
    if (label && lcap) (void)snprintf(label, lcap, "Win32 GDI Patron");
    if (st->w != req->width || st->h != req->height || !st->surf_id || !st->bgra) {
        p_gdi_selftest_cleanup(st);
        if (st->gdi->surface_create(st->gdi->ctx, 0x54455354u, req->width, req->height, &st->surf_id) != P_GDI_OK) {
            if (detail && dcap) (void)snprintf(detail, dcap, "GDI surface creation failed");
            return -2;
        }
        st->bgra = (uint8_t *)bs_mem_host_calloc(st->mem, (uint64_t)req->width * req->height, 4u);
        if (!st->bgra) { p_gdi_selftest_cleanup(st); return -3; }
        st->w = req->width; st->h = req->height;
    }
    gdi_draw_tri(st->bgra, st->w, st->h, req->phase_rad);
    p_gdi_flush_desc_t fd; (void)bs_mem_zero(st->mem, &fd, sizeof(fd));
    fd.src_width = st->w; fd.src_height = st->h; fd.src_pitch = st->w * 4u;
    fd.flags = P_GDI_FLUSH_OPAQUE_ALPHA;
    if (st->gdi->surface_flush(st->gdi->ctx, st->surf_id, &fd, st->bgra, st->w * st->h * 4u) != P_GDI_OK) {
        if (detail && dcap) (void)snprintf(detail, dcap, "GDI surface flush to Metal texture failed");
        return -4;
    }
    p_gdi_surface_info_t info; (void)bs_mem_zero(st->mem, &info, sizeof(info));
    if (st->gdi->surface_get_info(st->gdi->ctx, st->surf_id, &info) != P_GDI_OK || !BS_TEX_ID_IS_VALID(info.tex_id)) {
        if (detail && dcap) (void)snprintf(detail, dcap, "GDI surface Metal texture handle missing");
        return -5;
    }
    *out_tex = info.tex_id;
    if (detail && dcap) (void)snprintf(detail, dcap, "GDI surface_flush RGB triangle OK");
    return 0;
}

void p_gdi_selftest_register(p_gdi_selftest_t *st, const bs_forge_services_v1_t *svc,
                             const p_gdi_service_v1_t *gdi, bs_mem_t *mem) {
    if (!st || !svc || !svc->register_capability || !gdi) return;
    st->gdi = gdi; st->mem = mem;
    st->svc.size = (uint32_t)sizeof(st->svc); st->svc.abi_version = BS_SELFTEST_GFX_ABI_V1;
    st->svc.ctx = st; st->svc.render_frame = gdi_st_render; st->svc.cleanup = p_gdi_selftest_cleanup;
    bs_cap_desc_v1_t cap = {
        (uint32_t)sizeof(cap), BS_CAP_DOMAIN_FEATURE, "selftest.gfx.gdi", "gdi.selftest.1.0",
        BS_CAP_VERSION(1u, 0u, 0u), BS_CAP_PRIO_BUILTIN, BS_SELFTEST_GFX_ABI_V1, 0u, &st->svc
    };
    (void)svc->register_capability(svc->host_ctx, svc->self_service_id, &cap);
}
