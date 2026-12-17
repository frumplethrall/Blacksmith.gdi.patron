/*
 * Blacksmith/patrons/patron_gdi/include/p_gdi_contract.h
 * Sealed Pure-C11 API for Tier-1 Forge Subsystem "gdi.v1".
 *
 * ZERO Metal, Objective-C, AppKit, Win32, Vulkan, Direct3D, or Wine headers;
 * ZERO static inline functions.
 * Exports strictly ONE subsystem getter: p_gdi_get_contract_v1().
 * Publishes versioned service P_GDI_SERVICE_NAME ("gdi.v1") via bs_forge_lookup_service().
 */
#ifndef P_GDI_CONTRACT_H
#define P_GDI_CONTRACT_H

#include "bs_abi_patron_services.h"
#include "bs_forge_services_contract.h"

#ifdef __cplusplus
extern "C" {
#endif

const bs_forge_services_contract_v1_t *p_gdi_get_contract_v1(void);

#ifdef __cplusplus
}
#endif

#endif /* P_GDI_CONTRACT_H */
