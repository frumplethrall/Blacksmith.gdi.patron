/* gdi.patron/src/p_gdi_selftest.h — Rotating RGB triangle self-test over GDI surface pipeline. */
#ifndef P_GDI_SELFTEST_H
#define P_GDI_SELFTEST_H

#include "bs_abi_patron_services.h"
#include "bs_abi_selftest.h"
#include "bs_bellows_mem_ops.h"
#include "bs_forge_services_contract.h"

typedef struct p_gdi_selftest {
    const p_gdi_service_v1_t     *gdi;
    bs_mem_t                     *mem;
    uint32_t                      surf_id, w, h;
    uint8_t                      *bgra;
    bs_selftest_gfx_service_v1_t  svc;
} p_gdi_selftest_t;

void p_gdi_selftest_register(p_gdi_selftest_t *st, const bs_forge_services_v1_t *svc,
                             const p_gdi_service_v1_t *gdi, bs_mem_t *mem);
void p_gdi_selftest_cleanup(void *vctx);
#endif
