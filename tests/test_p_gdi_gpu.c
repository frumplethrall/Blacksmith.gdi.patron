/*
 * Blacksmith/patrons/patron_gdi/tests/test_p_gdi_gpu.c
 * Pure-C11 Metal 4 GPU TDD test for Tier-1 Forge Subsystem "gdi.v1".
 * Compiled with -std=c11 -Wall -Wextra -Werror (ZERO Metal, ObjC, AppKit, Win32, or Wine headers!).
 */
#include "bs_core.h"
#include "bs_forge.h"
#include "bs_shopkeep_host.h"
#include "p_gdi_contract.h"
#include "bs_forge_resource_contract.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "bs_bellows_mem_ops.h"
#include "bs_bellows_os.h"
#include <string.h>

typedef struct test_present_log {
    uint32_t calls;
    uint32_t last_sid;
    uint32_t last_hwnd;
    uint32_t last_w;
    uint32_t last_h;
    uint32_t last_pitch;
    uint8_t  first_px[4];
} test_present_log_t;

static void on_gdi_present(void *sink_ctx, uint32_t sid, uint32_t hwnd,
                           uint32_t w, uint32_t h, uint32_t pitch, const void *bgra) {
    test_present_log_t *log = (test_present_log_t *)sink_ctx;
    log->calls++;
    log->last_sid   = sid;
    log->last_hwnd  = hwnd;
    log->last_w     = w;
    log->last_h     = h;
    log->last_pitch = pitch;
    if (bgra && w > 0u && h > 0u) bs_mem_copy(NULL, log->first_px, 4u, bgra, 4u);
}

static uint32_t pack_bgra(uint8_t b, uint8_t g, uint8_t r, uint8_t a) {
    return (uint32_t)b | ((uint32_t)g << 8) | ((uint32_t)r << 16) | ((uint32_t)a << 24);
}

int main(void) {
    bs_core_create_info_t cci;
    bs_mem_zero(NULL, &cci, sizeof(cci));
    bs_core_t *core = bs_core_create(&cci);
    assert(core != NULL);

    bs_forge_create_info_t fci;
    bs_mem_zero(NULL, &fci, sizeof(fci));
    fci.core = core;
    bs_forge_t *forge = bs_forge_create(&fci);
    assert(forge != NULL);

    /* T1: Register gdi.v1 and discover sealed service vtable */
    int rc = bs_forge_register_contract(forge, p_gdi_get_contract_v1());
    if (rc != BS_FORGE_OK) {
        fprintf(stderr, "FAIL T1: bs_forge_register_contract(gdi.v1) rc=%d\n", rc);
        return 1;
    }
    p_gdi_service_v1_t *gdi = (p_gdi_service_v1_t *)bs_forge_lookup_service(forge, P_GDI_SERVICE_NAME);
    const bs_forge_resource_service_v1_t *rsvc =
        (const bs_forge_resource_service_v1_t *)bs_forge_lookup_service(forge, BS_FORGE_SERVICE_RESOURCE_V1);
    assert(gdi != NULL && gdi->abi_version == BS_FORGE_ABI_VERSION);
    assert(rsvc != NULL && rsvc->res != NULL && rsvc->vt != NULL && rsvc->vt->readback_tex_cpu != NULL);
    assert(bs_forge_register_contract(forge, p_gdi_get_contract_v1()) == BS_FORGE_ERR_DUP_ID);

    test_present_log_t plog;
    bs_mem_zero(NULL, &plog, sizeof(plog));
    gdi->set_present_sink(gdi->ctx, on_gdi_present, &plog);
    printf("[PASS] T1_GDI_REGISTER: discovered %s (id=%u)\n", P_GDI_SERVICE_NAME, P_GDI_PATRON_ID);

    /* T2: Create 64x64 surface, full BGRA upload, GPU readback exact + present sink */
    uint32_t sid1 = 0u;
    assert(gdi->surface_create(gdi->ctx, 0x1001u, 64u, 64u, &sid1) == P_GDI_OK);
    assert(sid1 >= 1u && sid1 <= P_GDI_MAX_SURFACES);

    p_gdi_surface_info_t info;
    bs_mem_zero(NULL, &info, sizeof(info));
    assert(gdi->surface_get_info(gdi->ctx, sid1, &info) == P_GDI_OK);
    assert(info.width == 64u && info.height == 64u && info.hwnd == 0x1001u);
    assert(BS_TEX_ID_IS_VALID(info.tex_id));

    uint32_t frame[64 * 64];
    for (uint32_t i = 0u; i < 64u * 64u; i++) frame[i] = pack_bgra(255u, 0u, 0u, 255u); /* Blue */
    p_gdi_flush_desc_t fd;
    bs_mem_zero(NULL, &fd, sizeof(fd));
    fd.flags = P_GDI_FLUSH_PRESENT;
    assert(gdi->surface_flush(gdi->ctx, sid1, &fd, frame, (uint32_t)sizeof(frame)) == P_GDI_OK);
    assert(plog.calls == 1u && plog.last_sid == sid1 && plog.last_hwnd == 0x1001u);
    assert(plog.last_w == 64u && plog.last_h == 64u && plog.first_px[0] == 255u && plog.first_px[3] == 255u);

    uint32_t rb[64 * 64];
    bs_mem_zero(NULL, rb, sizeof(rb));
    assert(rsvc->vt->readback_tex_cpu(rsvc->res, info.tex_id, 64u, 64u, 64u * 4u, rb, (uint32_t)sizeof(rb)) == BS_CORE_OK);
    assert(rb[0] == pack_bgra(255u, 0u, 0u, 255u) && rb[63 * 64 + 63] == pack_bgra(255u, 0u, 0u, 255u));
    printf("[PASS] T2_GDI_FULL_UPLOAD_AND_PRESENT: tex_id=0x%llx BGRA=(255,0,0,255) sink_calls=%u\n",
           (unsigned long long)info.tex_id.raw, plog.calls);

    /* T3: Dirty-rect partial update (16..32, 16..32 -> Green; corners stay Blue) */
    for (uint32_t y = 16u; y < 32u; y++) {
        for (uint32_t x = 16u; x < 32u; x++) frame[y * 64u + x] = pack_bgra(0u, 255u, 0u, 255u);
    }
    bs_mem_zero(NULL, &fd, sizeof(fd));
    fd.dirty.left = 16; fd.dirty.top = 16; fd.dirty.right = 32; fd.dirty.bottom = 32;
    assert(gdi->surface_flush(gdi->ctx, sid1, &fd, frame, (uint32_t)sizeof(frame)) == P_GDI_OK);
    assert(rsvc->vt->readback_tex_cpu(rsvc->res, info.tex_id, 64u, 64u, 64u * 4u, rb, (uint32_t)sizeof(rb)) == BS_CORE_OK);
    assert(rb[0] == pack_bgra(255u, 0u, 0u, 255u));
    assert(rb[20 * 64 + 20] == pack_bgra(0u, 255u, 0u, 255u));
    assert(rb[40 * 64 + 40] == pack_bgra(255u, 0u, 0u, 255u));
    printf("[PASS] T3_GDI_DIRTY_RECT: interior=(0,255,0,255) border=(255,0,0,255)\n");

    /* T4: Bottom-up Win32 DIB + OPAQUE_ALPHA (row 0 in src = Red alpha=0 -> row 63 on GPU alpha=255) */
    uint32_t dib[64 * 64];
    for (uint32_t y = 0u; y < 64u; y++) {
        uint32_t c = (y == 0u) ? pack_bgra(0u, 0u, 255u, 0u) : pack_bgra(10u, 20u, 30u, 0u);
        for (uint32_t x = 0u; x < 64u; x++) dib[y * 64u + x] = c;
    }
    bs_mem_zero(NULL, &fd, sizeof(fd));
    fd.flags = P_GDI_FLUSH_BOTTOM_UP | P_GDI_FLUSH_OPAQUE_ALPHA;
    assert(gdi->surface_flush(gdi->ctx, sid1, &fd, dib, (uint32_t)sizeof(dib)) == P_GDI_OK);
    assert(rsvc->vt->readback_tex_cpu(rsvc->res, info.tex_id, 64u, 64u, 64u * 4u, rb, (uint32_t)sizeof(rb)) == BS_CORE_OK);
    assert(rb[0] == pack_bgra(10u, 20u, 30u, 255u));
    assert(rb[63 * 64 + 0] == pack_bgra(0u, 0u, 255u, 255u));
    printf("[PASS] T4_GDI_BOTTOM_UP_AND_OPAQUE_ALPHA: top=(10,20,30,255) bottom=(0,0,255,255)\n");

    /* T5: 2D surface_blit (SRCCOPY + SRCALPHA 50% blend) between two GDI surfaces */
    uint32_t sid2 = 0u;
    assert(gdi->surface_create(gdi->ctx, 0x1002u, 32u, 32u, &sid2) == P_GDI_OK);
    uint32_t src_px[32 * 32];
    for (uint32_t i = 0u; i < 32u * 32u; i++) src_px[i] = pack_bgra(0u, 200u, 100u, 255u);
    bs_mem_zero(NULL, &fd, sizeof(fd));
    assert(gdi->surface_flush(gdi->ctx, sid2, &fd, src_px, (uint32_t)sizeof(src_px)) == P_GDI_OK);

    /* Fill sid1 with black opaque first */
    for (uint32_t i = 0u; i < 64u * 64u; i++) frame[i] = pack_bgra(0u, 0u, 0u, 255u);
    assert(gdi->surface_flush(gdi->ctx, sid1, &fd, frame, (uint32_t)sizeof(frame)) == P_GDI_OK);

    /* SRCCOPY into (4, 4, 16x16) */
    p_gdi_blit_desc_t bd;
    bs_mem_zero(NULL, &bd, sizeof(bd));
    bd.dst_x = 4; bd.dst_y = 4; bd.src_x = 0; bd.src_y = 0; bd.width = 16u; bd.height = 16u;
    bd.mode = P_GDI_BLIT_SRCCOPY; bd.const_alpha = 255u;
    assert(gdi->surface_blit(gdi->ctx, sid1, sid2, &bd) == P_GDI_OK);

    /* SRCALPHA (const_alpha=128 ~= 50%) into (32, 32, 16x16) */
    bd.dst_x = 32; bd.dst_y = 32; bd.mode = P_GDI_BLIT_SRCALPHA; bd.const_alpha = 128u;
    assert(gdi->surface_blit(gdi->ctx, sid1, sid2, &bd) == P_GDI_OK);

    assert(rsvc->vt->readback_tex_cpu(rsvc->res, info.tex_id, 64u, 64u, 64u * 4u, rb, (uint32_t)sizeof(rb)) == BS_CORE_OK);
    assert(rb[8 * 64 + 8] == pack_bgra(0u, 200u, 100u, 255u));
    uint32_t bl = rb[36 * 64 + 36];
    uint8_t bg = (uint8_t)((bl >> 8) & 0xFFu), br = (uint8_t)((bl >> 16) & 0xFFu);
    assert(bg >= 99u && bg <= 101u && br >= 49u && br <= 51u);
    printf("[PASS] T5_GDI_SURFACE_BLIT: srccopy=(0,200,100,255) srcalpha_50=(0,%u,%u,255)\n", bg, br);

    /* T6: Resize allocates fresh Option A bs_tex_id + new dimensions + destroy cleans up */
    bs_tex_id old_tid = info.tex_id;
    assert(gdi->surface_resize(gdi->ctx, sid1, 128u, 96u) == P_GDI_OK);
    assert(gdi->surface_get_info(gdi->ctx, sid1, &info) == P_GDI_OK);
    assert(info.width == 128u && info.height == 96u &&
           BS_TEX_ID_IS_VALID(info.tex_id) && info.tex_id.raw != old_tid.raw);
    assert(gdi->surface_destroy(gdi->ctx, sid1) == P_GDI_OK);
    assert(gdi->surface_destroy(gdi->ctx, sid2) == P_GDI_OK);
    assert(gdi->surface_get_info(gdi->ctx, sid1, &info) == P_GDI_ERR_NOENT);
    printf("[PASS] T6_GDI_RESIZE_AND_DESTROY: tex_id 0x%llx->0x%llx 128x96 clean teardown\n",
           (unsigned long long)old_tid.raw, (unsigned long long)info.tex_id.raw);

    /* T7: Multi-instance isolation (second Forge instance independent) */
    bs_forge_t *forge2 = bs_forge_create(&fci);
    assert(forge2 != NULL);
    assert(bs_forge_register_contract(forge2, p_gdi_get_contract_v1()) == BS_FORGE_OK);
    p_gdi_service_v1_t *gdi2 = (p_gdi_service_v1_t *)bs_forge_lookup_service(forge2, P_GDI_SERVICE_NAME);
    assert(gdi2 != NULL && gdi2->ctx != gdi->ctx);
    bs_forge_destroy(forge2);
    printf("[PASS] T7_GDI_MULTI_INSTANCE: independent Forge GDI runtimes isolated\n");

    int fails = 0;

    /* T8: Overlapping horizontal SRCALPHA self-blit (src==dst, dy==sy, dx>sx) + int64 bounds clip */
    {
        uint32_t sid_ovl = 0u;
        assert(gdi->surface_create(gdi->ctx, 0x1008u, 32u, 8u, &sid_ovl) == P_GDI_OK);
        p_gdi_surface_info_t oinfo;
        bs_mem_zero(NULL, &oinfo, sizeof(oinfo));
        assert(gdi->surface_get_info(gdi->ctx, sid_ovl, &oinfo) == P_GDI_OK);

        const uint32_t kRed   = pack_bgra(  0u,   0u, 255u, 255u);
        const uint32_t kGreen = pack_bgra(  0u, 255u,   0u, 255u);
        const uint32_t kBlue  = pack_bgra(255u,   0u,   0u, 255u);
        const uint32_t kWhite = pack_bgra(255u, 255u, 255u, 255u);
        const uint32_t kBlack = pack_bgra(  0u,   0u,   0u, 255u);

        uint32_t ovl_src[32 * 8];
        for (uint32_t y = 0u; y < 8u; y++) {
            for (uint32_t x = 0u; x < 32u; x++) {
                uint32_t col = kBlack;
                if (y < 4u) {
                    if (x < 4u)       col = kRed;
                    else if (x < 8u)  col = kGreen;
                    else if (x < 12u) col = kBlue;
                    else if (x < 16u) col = kWhite;
                }
                ovl_src[y * 32u + x] = col;
            }
        }
        bs_mem_zero(NULL, &fd, sizeof(fd));
        assert(gdi->surface_flush(gdi->ctx, sid_ovl, &fd, ovl_src, (uint32_t)sizeof(ovl_src)) == P_GDI_OK);

        /* Shift 16x4 strip right by 4 pixels using SRCALPHA self-blit */
        p_gdi_blit_desc_t obd;
        bs_mem_zero(NULL, &obd, sizeof(obd));
        obd.dst_x = 4; obd.dst_y = 0;
        obd.src_x = 0; obd.src_y = 0;
        obd.width = 16u; obd.height = 4u;
        obd.mode  = P_GDI_BLIT_SRCALPHA;
        obd.const_alpha = 255u;
        assert(gdi->surface_blit(gdi->ctx, sid_ovl, sid_ovl, &obd) == P_GDI_OK);

        uint32_t orb[32 * 8];
        bs_mem_zero(NULL, orb, sizeof(orb));
        assert(rsvc->vt->readback_tex_cpu(rsvc->res, oinfo.tex_id, 32u, 8u, 32u * 4u, orb, (uint32_t)sizeof(orb)) == BS_CORE_OK);

        int t8_ok = (orb[0]  == kRed   &&
                     orb[4]  == kRed   &&
                     orb[8]  == kGreen &&
                     orb[12] == kBlue  &&
                     orb[16] == kWhite &&
                     orb[3 * 32 + 8]  == kGreen &&
                     orb[3 * 32 + 12] == kBlue  &&
                     orb[3 * 32 + 16] == kWhite);
        if (!t8_ok) {
            fprintf(stderr, "[FAIL] T8_GDI_OVERLAP_SRCALPHA_SELF_BLIT: got x0=0x%08X x4=0x%08X x8=0x%08X x12=0x%08X x16=0x%08X (exp R=0x%08X G=0x%08X B=0x%08X W=0x%08X)\n",
                    orb[0], orb[4], orb[8], orb[12], orb[16], kRed, kGreen, kBlue, kWhite);
            fails++;
        } else {
            printf("[PASS] T8_GDI_OVERLAP_SRCALPHA_SELF_BLIT: overlapping horizontal shift [R,G,B,W] exact\n");
        }

        /* T9: Flush src_w = 0x40000001u 32-bit pitch overflow guard */
        uint32_t small_buf[16];
        bs_mem_zero(NULL, small_buf, sizeof(small_buf));
        p_gdi_flush_desc_t ovf_fd;
        bs_mem_zero(NULL, &ovf_fd, sizeof(ovf_fd));
        ovf_fd.src_width  = 0x40000001u;
        ovf_fd.src_height = 1u;
        ovf_fd.src_pitch  = 0u;
        int rc_ovf0 = gdi->surface_flush(gdi->ctx, sid_ovl, &ovf_fd, small_buf, (uint32_t)sizeof(small_buf));
        ovf_fd.src_pitch  = 64u;
        int rc_ovf1 = gdi->surface_flush(gdi->ctx, sid_ovl, &ovf_fd, small_buf, (uint32_t)sizeof(small_buf));
        if (rc_ovf0 != P_GDI_ERR_INVALID || rc_ovf1 != P_GDI_ERR_INVALID) {
            fprintf(stderr, "[FAIL] T9_GDI_FLUSH_PITCH_OVERFLOW_GUARD: rc_ovf0=%d rc_ovf1=%d (expected %d)\n",
                    rc_ovf0, rc_ovf1, P_GDI_ERR_INVALID);
            fails++;
        } else {
            printf("[PASS] T9_GDI_FLUSH_PITCH_OVERFLOW_GUARD: src_w=0x40000001 rejected with P_GDI_ERR_INVALID\n");
        }

        /* T10: Signed int32_t overflow guard in blit bounds clipping */
        p_gdi_blit_desc_t clip_bd;
        bs_mem_zero(NULL, &clip_bd, sizeof(clip_bd));
        clip_bd.dst_x = 0x7FFFFFF0; clip_bd.dst_y = 0;
        clip_bd.src_x = 0;          clip_bd.src_y = 0;
        clip_bd.width = 64u;        clip_bd.height = 4u;
        clip_bd.mode  = P_GDI_BLIT_SRCALPHA;
        clip_bd.const_alpha = 255u;
        assert(gdi->surface_blit(gdi->ctx, sid_ovl, sid_ovl, &clip_bd) == P_GDI_OK);
        printf("[PASS] T10_GDI_BLIT_INT64_CLIP: dst_x=0x7FFFFFF0 clipped cleanly without overflow\n");

        assert(gdi->surface_destroy(gdi->ctx, sid_ovl) == P_GDI_OK);
    }

    bs_forge_destroy(forge);
    bs_core_destroy(core);

    /* T11: Temper 2D texture-dimension clamp enforcement via forge.temper.v1 */
    {
        const char *tf = "/tmp/bs_test_gdi_temper_clamp.temper";
        const char *body = "base=apple_m1\nmax_tex_dim_2d=128\n";
        assert(bs_os_write_file_atomic(tf, body, strlen(body)) == 0);

        bs_core_create_info_t cci2;
        bs_mem_zero(NULL, &cci2, sizeof(cci2));
        bs_core_t *core2 = bs_core_create(&cci2);
        assert(core2 != NULL);

        bs_forge_create_info_t fci2;
        bs_mem_zero(NULL, &fci2, sizeof(fci2));
        fci2.core            = core2;
        fci2.temper_override = tf;
        bs_forge_t *forge2 = bs_forge_create(&fci2);
        assert(forge2 != NULL);
        assert(bs_forge_register_contract(forge2, p_gdi_get_contract_v1()) == BS_FORGE_OK);

        p_gdi_service_v1_t *gdi2 = (p_gdi_service_v1_t *)bs_forge_lookup_service(forge2, P_GDI_SERVICE_NAME);
        assert(gdi2 != NULL);

        uint32_t sid_bad = 0u, sid_ok = 0u;
        int rc_bad = gdi2->surface_create(gdi2->ctx, 0x2001u, 256u, 64u, &sid_bad);
        int rc_ok  = gdi2->surface_create(gdi2->ctx, 0x2002u, 128u, 64u, &sid_ok);
        if (rc_bad != P_GDI_ERR_INVALID || rc_ok != P_GDI_OK || sid_ok == 0u) {
            fprintf(stderr, "[FAIL] T11_GDI_TEMPER_DIM_CLAMP: rc_bad=%d rc_ok=%d sid_ok=%u\n",
                    rc_bad, rc_ok, sid_ok);
            fails++;
        } else {
            printf("[PASS] T11_GDI_TEMPER_DIM_CLAMP: 256x64 rejected (%d), 128x64 accepted (%d) under max_tex_dim_2d=128\n",
                   rc_bad, rc_ok);
        }
        if (sid_ok != 0u) (void)gdi2->surface_destroy(gdi2->ctx, sid_ok);
        bs_forge_destroy(forge2);
        bs_core_destroy(core2);
        (void)bs_os_unlink(tf);
    }

    {
        bs_selftest_showcase_cfg_t scfg;
        bs_selftest_showcase_report_t srep;
        (void)bs_mem_zero(NULL, &scfg, sizeof(scfg));
        scfg.size = (uint32_t)sizeof(scfg); scfg.width = 128u; scfg.height = 128u;
        scfg.frames_per_stage = 2u; scfg.patrons_dir = "build";
        int src = bs_host_run_gfx_showcase(&scfg, &srep);
        if (src != BS_FORGE_OK || !srep.passed || srep.stage_count != 1u ||
            strcmp(srep.stages[0].cap_name, "selftest.gfx.gdi") != 0 ||
            srep.stages[0].non_black_texels == 0u || srep.stages[0].nan_texels != 0u) {
            fprintf(stderr, "[FAIL] T12_GDI_SELFTEST_SHOWCASE: rc=%d pass=%u cap='%s' lit=%u (%s)\n",
                    src, srep.passed, srep.stages[0].cap_name, srep.stages[0].non_black_texels, srep.stages[0].detail);
            fails++;
        } else {
            printf("[PASS] T12_GDI_SELFTEST_SHOWCASE: dynamic gdi.patron RGB triangle verified (lit=%u/%u)\n",
                   srep.stages[0].non_black_texels, srep.stages[0].sampled_texels);
        }
    }

    printf("BS_SUBSYS_GDI_GPU_SUMMARY: fails=%d\n", fails);
    return (fails == 0) ? 0 : 1;
}
