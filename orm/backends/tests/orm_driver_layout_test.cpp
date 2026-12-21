#include <orm_driver_base.h>

#include <cstddef>
#include <type_traits>

static_assert(sizeof(orm_driver_header) == 8u, "driver header size");
static_assert(offsetof(orm_driver_header, struct_size) == 0u, "size offset");
static_assert(offsetof(orm_driver_header, abi_version) == 4u, "version offset");
static_assert(std::is_standard_layout<orm_driver_header>::value, "header layout");
static_assert(std::is_standard_layout<orm_driver_bytes>::value, "view layout");
static_assert(std::is_standard_layout<orm_driver_table>::value, "table layout");
static_assert(std::is_same<decltype(orm_driver_bytes::size), uint64_t>::value,
              "view length width");

int main() { return 0; }
