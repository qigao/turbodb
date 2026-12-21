#ifndef ORM_DRIVER_BASE_H
#define ORM_DRIVER_BASE_H

#include <stdint.h>
#include <turbodb/types.h>

#if defined(_WIN32)
#define ORM_DRIVER_CALL __cdecl
#else
#define ORM_DRIVER_CALL
#endif

#define ORM_DRIVER_HEADER_BYTES UINT32_C(8)
#define ORM_DRIVER_DESCRIPTOR_MAX_BYTES UINT32_C(65536)
#define ORM_DRIVER_ID_MAX_BYTES UINT32_C(63)
#define ORM_DRIVER_BUNDLE_ID_BYTES UINT32_C(32)

/* SDK fingerprint for driver info. Refresh on ABI or dependency changes.
 * SHA-256("TurboDB|ABI=1|CFlowABI=4|CSerdeReaderABI=1|CMetaDataABI=1"). */
#define ORM_DRIVER_BUNDLE_ID_INIT { \
  UINT8_C(0x8e), UINT8_C(0x43), UINT8_C(0xde), UINT8_C(0xb4), \
  UINT8_C(0x13), UINT8_C(0x54), UINT8_C(0xdc), UINT8_C(0x45), \
  UINT8_C(0x16), UINT8_C(0x1c), UINT8_C(0xa0), UINT8_C(0x62), \
  UINT8_C(0xa5), UINT8_C(0xad), UINT8_C(0xc3), UINT8_C(0x59), \
  UINT8_C(0x21), UINT8_C(0x1c), UINT8_C(0x3b), UINT8_C(0x15), \
  UINT8_C(0xa0), UINT8_C(0xe6), UINT8_C(0x85), UINT8_C(0xc3), \
  UINT8_C(0x66), UINT8_C(0x21), UINT8_C(0x35), UINT8_C(0x51), \
  UINT8_C(0x61), UINT8_C(0x76), UINT8_C(0xbe), UINT8_C(0x27) \
}

#ifdef __cplusplus
extern "C" {
#endif

/* Native C layout, not a serialized format or a proof of pointer validity. */
typedef struct orm_driver_header {
  uint32_t struct_size;
  uint32_t abi_version;
} orm_driver_header;

typedef struct orm_driver_bytes {
  const void *data;
  uint64_t size;
} orm_driver_bytes;

typedef struct orm_driver_table {
  const void *data;
  uint32_t bytes;
  uint32_t reserved;
} orm_driver_table;

#ifdef __cplusplus
}
#endif

#endif
