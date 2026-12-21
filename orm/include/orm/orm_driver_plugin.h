#ifndef ORM_DRIVER_PLUGIN_H
#define ORM_DRIVER_PLUGIN_H

#include "orm_driver_interface.h"

#include <cmeta/plugin.h>

/*
 * Driver plugins follow the exact Salts Plugin ABI epoch used to build this
 * TurboDB source tree.  Binary compatibility is still exact at load time:
 * every manifest/query uses CMETA_PLUGIN_ABI_VERSION and Salts rejects a
 * different host epoch.  Do not freeze the source SDK to one dependency epoch.
 */
#define ORM_DRIVER_PLUGIN_EXPORT_ID "driver"

/*
 * Construct the canonical Plugin publication row.  The descriptor and typed
 * interface value are borrowed from the plugin module and therefore remain
 * usable only while the host retains a live CMeta::Plugin lease.
 */
CMETA_INLINE cmeta_plugin_export orm_driver_plugin_export(
    orm_driver_interface *driver, uint64_t capabilities) {
#ifdef __cplusplus
  cmeta_plugin_export entry{};
#else
  cmeta_plugin_export entry = {0};
#endif
  entry.struct_size = CMETA_PLUGIN_EXPORT_SIZE;
  entry.kind = CMETA_PLUGIN_EXPORT_INTERFACE;
  entry.contract_version = ORM_DRIVER_INTERFACE_CONTRACT_VERSION;
  entry.capabilities = capabilities;
  entry.export_id = ORM_DRIVER_PLUGIN_EXPORT_ID;
  entry.contract_id = ORM_DRIVER_INTERFACE_CONTRACT_ID;
  entry.value.interface.desc = TurboDb_Driver_interface();
  entry.value.interface.value = driver;
  return entry;
}

#endif /* ORM_DRIVER_PLUGIN_H */
