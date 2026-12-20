#ifndef ORM_DRIVER_BASE_H
#define ORM_DRIVER_BASE_H

#include <stdint.h>

#if defined(_WIN32)
#define ORM_DRIVER_CALL __cdecl
#else
#define ORM_DRIVER_CALL
#endif

#define ORM_DRIVER_ABI_VERSION UINT32_C(3)
#define ORM_DRIVER_HEADER_BYTES UINT32_C(8)
#define ORM_DRIVER_DESCRIPTOR_MAX_BYTES UINT32_C(65536)
#define ORM_DRIVER_ID_MAX_BYTES UINT32_C(63)
#define ORM_DRIVER_BUNDLE_ID_BYTES UINT32_C(32)

/*
 * Driver ABI 3 SDK bundle. Rebuild the host and drivers together.
 * SHA-256("TurboDB|DriverABI=3|ORM_C_ABI=4|CFlowABI=4|CSerdeReaderABI=1|CMetaDataABI=1").
 * #35 owns the release manifest/cutover; host and modules must compile against
 * the same SDK bundle rather than inventing fixture-local IDs.
 */
#define ORM_DRIVER_BUNDLE_ID_INIT { \
  UINT8_C(0xae), UINT8_C(0x20), UINT8_C(0x94), UINT8_C(0x5c), \
  UINT8_C(0x46), UINT8_C(0x79), UINT8_C(0x2b), UINT8_C(0x97), \
  UINT8_C(0x4f), UINT8_C(0x7d), UINT8_C(0x4b), UINT8_C(0x61), \
  UINT8_C(0x48), UINT8_C(0xdc), UINT8_C(0xfc), UINT8_C(0x48), \
  UINT8_C(0x72), UINT8_C(0xd1), UINT8_C(0x2b), UINT8_C(0xcc), \
  UINT8_C(0xe0), UINT8_C(0x03), UINT8_C(0x60), UINT8_C(0x39), \
  UINT8_C(0xa4), UINT8_C(0x9c), UINT8_C(0x2a), UINT8_C(0xc7), \
  UINT8_C(0x4c), UINT8_C(0x09), UINT8_C(0x40), UINT8_C(0x66) \
}

#ifdef __cplusplus
extern "C" {
#endif

/* Native C layout, not a serialized format or a proof of pointer validity. */
typedef struct orm_driver_header_v1 {
  uint32_t struct_size;
  uint32_t abi_version;
} orm_driver_header_v1;

typedef struct orm_driver_bytes_v1 {
  const void *data;
  uint64_t size;
} orm_driver_bytes_v1;

typedef struct orm_driver_table_v1 {
  const void *data;
  uint32_t bytes;
  uint32_t reserved;
} orm_driver_table_v1;

#ifdef __cplusplus
}
#endif

#endif
