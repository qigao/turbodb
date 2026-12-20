#ifndef ORM_MODEL_HPP
#define ORM_MODEL_HPP

#include "orm.h"

#include <cmeta/core_fixed_width.h>
#include <cmeta/data_reflect.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace orm {

// Optional Salts literal for callers that already use vstr.
namespace literals {
constexpr vstr operator""_vstr(const char *text, std::size_t size) noexcept {
  return {text, size};
}
} // namespace literals

class status_error final : public std::runtime_error {
public:
  status_error(orm_status_t status, const char *message)
      : std::runtime_error(message ? message : orm_status_message(status)),
        status_(status) {}
  [[nodiscard]] orm_status_t status() const noexcept { return status_; }
private:
  orm_status_t status_;
};

// CMeta generates translation-unit-local descriptors. Provide one definition
// of the binding in a source file and declare it in any shared row header.
namespace detail {
template <typename Row> inline constexpr bool databind_row = false;
template <typename Row> struct message_traits { static constexpr bool enabled = false; };
enum class field_state { absent, null, value };

// DataBind owns validation and the overlay outside CMeta's value graph.
// These operations also work for projection DTOs without a table mapping.
template <typename Row>
void validate_row(const Row &row) {
  if constexpr (message_traits<Row>::enabled)
    message_traits<Row>::get().validate(std::addressof(row), sizeof(Row));
}

template <typename Row>
field_state row_field_state(const Row &row, std::size_t i) {
  if constexpr (message_traits<Row>::enabled)
    return message_traits<Row>::get().state(std::addressof(row), i);
  return field_state::value;
}

// The generated descriptor contains pointers back into this exact object.
template <typename Binding> struct databind_owner {
  Binding binding{};
  explicit databind_owner(int (*bind)(Binding *)) {
    if (bind(&binding) != 0)
      throw status_error(ORM_STATUS_TYPE_ERROR, "DataBind row requires a CMeta VALUE binding");
  }
  databind_owner(const databind_owner &) = delete;
  databind_owner &operator=(const databind_owner &) = delete;
};
} // namespace detail

template <typename Row>
const cmeta_data_desc &row_data() noexcept(!detail::databind_row<Row>) = delete;

#define ORM_DECLARE_ROW(Type)                                                 \
  template <> const cmeta_data_desc &orm::row_data<Type>() noexcept
#define ORM_BIND_ROW(Type)                                                    \
  ORM_DECLARE_ROW(Type) {                                                     \
    return *cmeta_reflected_data(Type);                                       \
  }

// Include the declaration in the binding source too. Generated VALUE binding
// performs admission on first use and can report an unsupported native shape.
#define ORM_DECLARE_DATABIND_ROW(Type)                                        \
  template <> inline constexpr bool orm::detail::databind_row<Type> = true;    \
  template <> const cmeta_data_desc &orm::row_data<Type>()
#define ORM_BIND_DATABIND_ROW(Type)                                           \
  template <> const cmeta_data_desc &orm::row_data<Type>() {                   \
    static const orm::detail::databind_owner<Type##_native_cmeta_binding>      \
        owner(Type##_native_cmeta_value_bind);                                \
    return owner.binding.data;                                                \
  }

namespace detail {
template <typename Row, typename = void> inline constexpr bool has_row_data = false;
template <typename Row>
inline constexpr bool has_row_data<Row, std::void_t<decltype(row_data<Row>())>> = true;

template <typename Row>
const cmeta_data_desc &required_row_data() {
  if constexpr (has_row_data<Row>) {
    return row_data<Row>();
  } else {
    static_assert(has_row_data<Row>,
        "Missing ORM row binding. Include the header with ORM_DECLARE_ROW, "
        "ORM_DECLARE_DATABIND_ROW or ORM_DECLARE_MESSAGE and bind the row in one source file.");
  }
}

// C++ names and slices use string_view. Validate before creating a view so
// a null string pointer cannot silently become an empty text parameter.
constexpr vstr checked_view(vstr value) {
  if (!value.data && value.len)
    throw status_error(ORM_STATUS_INVALID_ARGUMENT, "missing text buffer");
  return value;
}
constexpr std::string_view text_view(std::string_view value) noexcept { return value; }
constexpr std::string_view text_view(const char *value) {
  if (!value) throw status_error(ORM_STATUS_NULL_VALUE, "null text parameter");
  return value;
}
constexpr std::string_view text_view(vstr value) {
  checked_view(value);
  return {value.data ? value.data : "", value.len};
}
template <typename Text>
using text_input = decltype(detail::text_view(std::declval<const Text &>()));

// Only the counted C representation crosses the runtime and driver boundary.
constexpr vstr view(std::string_view value) noexcept {
  return {value.data(), value.size()};
}
constexpr vstr view(vstr value) noexcept { return value; }
constexpr vstr view(const char *value) { return view(text_view(value)); }
inline void check_status(orm_status_t status, const orm_error_t &error) {
  if (status != ORM_STATUS_OK)
    throw status_error(status, error.message[0] ? error.message : nullptr);
}
inline orm_value_t value(std::nullptr_t) noexcept { return orm_null(); }
// Only actual bools bind as BOOLEAN. In particular a byte pointer is not true.
template <typename T, std::enable_if_t<std::is_same_v<T, bool>, int> = 0>
inline orm_value_t value(T input) noexcept { return orm_bool(input); }
inline orm_value_t value(orm_blob_t input) noexcept { return orm_blob_v(input); }
inline orm_value_t value(orm_value_t input) noexcept { return input; }
inline orm_value_t value(float input) noexcept { return orm_f64(input); }
inline orm_value_t value(double input) noexcept { return orm_f64(input); }
inline orm_value_t value(vstr input) {
  return orm_text_v(checked_view(input));
}
inline orm_value_t value(const char *input) {
  return value(view(input));
}
inline orm_value_t value(std::string_view input) noexcept {
  return orm_text_v(view(input));
}
inline orm_value_t value(const std::string &input) noexcept {
  return value(std::string_view(input));
}
template <typename T, std::enable_if_t<std::is_integral_v<T> &&
                                           std::is_signed_v<T> &&
                                           !std::is_same_v<T, bool>, int> = 0>
inline orm_value_t value(T input) noexcept {
  return orm_i64(static_cast<std::int64_t>(input));
}
template <typename T, std::enable_if_t<std::is_integral_v<T> &&
                                           std::is_unsigned_v<T> &&
                                           !std::is_same_v<T, bool>, int> = 0>
inline orm_value_t value(T input) noexcept {
  return orm_u64(static_cast<std::uint64_t>(input));
}

template <typename T> using encoded_value = decltype(value(std::declval<T>()));

inline std::string_view buffer_bytes(orm_value_t input) {
  vstr bytes;
  if (input.kind == ORM_VALUE_TEXT) bytes = input.data.text_value;
  else if (input.kind == ORM_VALUE_BLOB)
    bytes = {static_cast<const char *>(input.data.blob_value.data), input.data.blob_value.size};
  else throw status_error(ORM_STATUS_TYPE_ERROR, "expected a text or BLOB value");
  return text_view(bytes);
}

// Predicates and original values outlive their inputs. Preserve the type
// tag, but only reconstruct a view after the owning string has stopped moving.
inline orm_value_t save_parameter(orm_value_t input, std::string &bytes) {
  if (input.kind != ORM_VALUE_TEXT && input.kind != ORM_VALUE_BLOB) return input;
  bytes.assign(buffer_bytes(input));
  auto saved = orm_null();
  saved.kind = input.kind;
  return saved;
}
inline orm_value_t borrow_parameter(orm_value_t saved, const std::string &bytes) noexcept {
  if (saved.kind == ORM_VALUE_TEXT) return orm_text_v(view(bytes));
  if (saved.kind == ORM_VALUE_BLOB) return orm_blob(bytes.data(), bytes.size());
  return saved;
}

template <typename Row>
void check_storage(const cmeta_data_desc &shape) {
  if (!cmeta_data_desc_valid(&shape) || !shape.storage_type ||
      shape.storage_type->size != sizeof(Row) ||
      shape.storage_type->align != alignof(Row))
    throw status_error(ORM_STATUS_TYPE_ERROR, "row storage does not match Row");
}

// Reflection grants field-wise lifecycle through DataDesc. CFlow consumes
// TypeDesc callbacks instead. Keep both derived descriptors at stable addresses
// through publisher moves, subscriptions and destruction of managed fields.
template <typename Row>
const cmeta_data_desc &bound_row() {
  static const cmeta_type_traits traits{
      CMETA_TRAIT_COPY | CMETA_TRAIT_MOVE | CMETA_TRAIT_DESTROY,
      nullptr, nullptr, nullptr,
      [](void *to, const void *from) {
        if (!cmeta_data_trait_copy_construct(&required_row_data<Row>(), to, from)) return false;
        if constexpr (message_traits<Row>::enabled) {
          const auto &message = message_traits<Row>::get();
          message.restore(to, message.capture(from));
        }
        return true;
      },
      [](void *to, void *from) {
        if constexpr (message_traits<Row>::enabled) {
          const auto &message = message_traits<Row>::get();
          const auto flags = message.capture(from);
          cmeta_data_trait_move_construct(&required_row_data<Row>(), to, from);
          message.restore(to, flags);
          message.restore(from, {});
        } else {
          cmeta_data_trait_move_construct(&required_row_data<Row>(), to, from);
        }
      },
      [](void *object) {
        cmeta_data_trait_destroy(&required_row_data<Row>(), object);
        if constexpr (message_traits<Row>::enabled) message_traits<Row>::get().restore(object, {});
      }};
  static const cmeta_type_desc storage = [] {
    const auto &shape = required_row_data<Row>();
    check_storage<Row>(shape);
    if (!cmeta_data_value_traits_supported(&shape))
      throw status_error(ORM_STATUS_TYPE_ERROR, "row requires a complete CMeta value lifecycle");
    auto type = *shape.storage_type;
    type.traits = &traits;
    return type;
  }();
  static const cmeta_data_desc data = [] {
    auto shape = required_row_data<Row>();
    shape.storage_type = &storage;
    return shape;
  }();
  return data;
}

template <typename Row>
const cmeta_data_desc &checked_row(const cmeta_data_desc &shape) {
  check_storage<Row>(shape);
  if constexpr (has_row_data<Row>) {
    if (!cmeta_data_desc_equal(&row_data<Row>(), &shape) ||
        !cmeta_data_value_traits_supported(&shape))
      throw status_error(ORM_STATUS_TYPE_ERROR, "descriptor does not match the bound CMeta row");
    return bound_row<Row>();
  }
  // Existing hand-authored descriptors remain the caller's type witness.
  return shape;
}
} // namespace detail

// A model only names exceptions to the reflected defaults. Every field is
// selected. Keys are immutable and generated fields never enter assignments.
enum class column_role { writable, key, generated_key, read_only, insert_only };

namespace detail {
constexpr std::string_view mapping_name(std::string_view name, std::string_view = {}) noexcept {
  return name;
}
constexpr std::string_view mapping_name(vstr name, std::string_view = {}) {
  return text_view(name);
}
constexpr std::string_view mapping_name(const char *name, std::string_view fallback = {}) noexcept {
  return name ? std::string_view(name) : fallback;
}
} // namespace detail

struct column {
  std::string_view member;
  std::string_view name;
  column_role role;

  template <typename Field = std::string_view, typename Physical = std::string_view>
  constexpr column(const Field &field, const Physical &physical,
                   column_role policy = column_role::writable)
      : member(detail::mapping_name(field)), name(detail::mapping_name(physical)), role(policy) {}
};

namespace detail {
template <typename Field, typename Name>
constexpr column role_column(const Field &field, const Name &name, column_role role) {
  const auto member = mapping_name(field);
  return {member, mapping_name(name, member), role};
}
} // namespace detail

template <typename Field = std::string_view, typename Name = std::nullptr_t>
constexpr column key(const Field &field, const Name &name = nullptr) {
  return detail::role_column(field, name, column_role::key);
}
template <typename Field = std::string_view, typename Name = std::nullptr_t>
constexpr column generated_key(const Field &field, const Name &name = nullptr) {
  return detail::role_column(field, name, column_role::generated_key);
}
template <typename Field = std::string_view, typename Name = std::nullptr_t>
constexpr column read_only(const Field &field, const Name &name = nullptr) {
  return detail::role_column(field, name, column_role::read_only);
}
template <typename Field = std::string_view, typename Name = std::nullptr_t>
constexpr column insert_only(const Field &field, const Name &name = nullptr) {
  return detail::role_column(field, name, column_role::insert_only);
}

template <std::size_t N> struct table_mapping {
  std::string_view name;
  std::array<column, N> columns;
};

template <typename Name = std::string_view, typename... Columns>
constexpr auto table(const Name &name, Columns... fields) {
  return table_mapping<sizeof...(fields)>{detail::text_view(name), {fields...}};
}

// Specialize in the shared model header. Unmapped rows still work with open<Row>().
template <typename Row> inline constexpr auto model = nullptr;

namespace detail {
template <typename Row>
inline constexpr bool has_model = !std::is_same_v<decltype(model<Row>), const std::nullptr_t>;

inline bool is_key(column_role role) noexcept {
  return role == column_role::key || role == column_role::generated_key;
}

inline bool same_column(std::string_view a, std::string_view b) noexcept {
  // The plan emits unquoted identifiers. Reject case-only differences too.
  const auto fold = [](char ch) { return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch; };
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (fold(a[i]) != fold(b[i])) return false;
  return true;
}

using field_reader = orm_value_t (*)(const cmeta_data_desc &, const void *);

template <typename T>
orm_value_t read_scalar(const cmeta_data_desc &, const void *source) {
  T scalar;
  std::memcpy(&scalar, source, sizeof(scalar));
  return value(scalar);
}

template <typename Integer>
orm_value_t checked_bool8(Integer input) {
  if (input != 0 && input != 1)
    throw status_error(ORM_STATUS_OUT_OF_RANGE, "bool8 requires 0 or 1");
  return orm_bool(input == 1);
}

inline orm_value_t read_bool8(const cmeta_data_desc &, const void *source) {
  return checked_bool8(*static_cast<const std::uint8_t *>(source));
}

inline orm_value_t read_buffer(const cmeta_data_desc &data, const void *source) {
  const unsigned char *bytes = nullptr;
  std::size_t size = 0;
  const auto rc = cmeta_data_buffer_read(&data, source, SIZE_MAX, &bytes, &size);
  if (rc != CMETA_OK) {
    const auto status = rc == CMETA_OUT_OF_MEMORY ? ORM_STATUS_OUT_OF_MEMORY
        : rc == CMETA_CAPACITY_EXCEEDED ? ORM_STATUS_LIMIT_EXCEEDED
        : rc == CMETA_BUSY ? ORM_STATUS_BUSY : ORM_STATUS_TYPE_ERROR;
    throw status_error(status, "cannot borrow mapped buffer");
  }
  if (data.kind == CMETA_DATA_STRING)
    return orm_text_v({reinterpret_cast<const char *>(bytes), size});
  return orm_blob(bytes, size);
}

inline field_reader reader_for(const cmeta_data_desc &data) {
  // Resolve canonical native representations once. Neither size nor the
  // SQL column name alone is evidence of the field's C++ type.
  if (data.kind == CMETA_DATA_STRING || data.kind == CMETA_DATA_BYTES) {
    const auto *ops = cmeta_data_buffer_ops_of(&data);
    if (ops && ops->read) return read_buffer;
  }
  if (cmeta_data_desc_equal(&data, &cmeta_data_bool)) return read_scalar<bool>;
  if (cmeta_data_desc_equal(&data, &cmeta_bool8_cmeta_data)) return read_bool8;
  if (cmeta_data_desc_equal(&data, &cmeta_data_int)) return read_scalar<int>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_long)) return read_scalar<long>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_size)) return read_scalar<std::size_t>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_int8)) return read_scalar<std::int8_t>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_uint8)) return read_scalar<std::uint8_t>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_int16)) return read_scalar<std::int16_t>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_uint16)) return read_scalar<std::uint16_t>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_int32)) return read_scalar<std::int32_t>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_uint32)) return read_scalar<std::uint32_t>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_int64)) return read_scalar<std::int64_t>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_uint64)) return read_scalar<std::uint64_t>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_float)) return read_scalar<float>;
  if (cmeta_data_desc_equal(&data, &cmeta_data_double)) return read_scalar<double>;
  throw status_error(ORM_STATUS_UNSUPPORTED, "unsupported mapped field representation");
}

// A compiled schema supplies every persistent field and an explicit key order.
// Storage compatibility is specific to the schema compiler's selected dialect.
template <std::size_t N, typename Declaration>
struct compiled_table : table_mapping<N> {
  std::array<Declaration, N> declarations;
};

template <typename Row>
const cmeta_data_struct_shape &row_structure() {
  const auto &data = bound_row<Row>();
  if (data.kind != CMETA_DATA_STRUCT)
    throw status_error(ORM_STATUS_TYPE_ERROR, "expected a CMeta record");
  const auto &shape = data.abi_version == CMETA_DATA_DESC_REFLECTION_ABI_VERSION
      ? static_cast<const cmeta_data_reflection_shape *>(data.shape)->structure
      : *static_cast<const cmeta_data_struct_shape *>(data.shape);
  if (!shape.layout || shape.layout->field_count != shape.field_count)
    throw status_error(ORM_STATUS_TYPE_ERROR, "expected a CMeta field layout");
  return shape;
}

template <typename Row, typename Member>
std::size_t member_index(const cmeta_data_struct_shape &shape, Member Row::*member) {
  static_assert(std::is_standard_layout_v<Row> && std::is_default_constructible_v<Row>,
                "member queries require a default-constructible, standard-layout row");
  if (!member) throw status_error(ORM_STATUS_INVALID_ARGUMENT, "null row member");
  // Compare addresses within one live record. A member pointer has no
  // portable integer encoding and need not be a byte offset.
  Row sample{};
  const auto *base = reinterpret_cast<const unsigned char *>(std::addressof(sample));
  const void *target = std::addressof(sample.*member);
  for (std::size_t i = 0; i < shape.field_count; ++i)
    if (base + shape.fields[i].offset == target && shape.layout->fields[i].size == sizeof(Member))
      return i;
  throw status_error(ORM_STATUS_TYPE_ERROR, "member absent from CMeta row");
}

// Stable descriptor borrowed by DataBind and CFlow for the publisher lifetime.
// Only field lookup names change. Layout, stable IDs and lifecycle come from Row.
class model_plan final {
public:
  static constexpr std::size_t capacity = CMETA_DATA_REFLECTION_MAX_FIELDS;

  template <typename Row, std::size_t N, typename Declaration>
  model_plan(const cmeta_data_desc &row, const compiled_table<N, Declaration> &mapping,
             message_traits<Row> traits)
      : model_plan(row, static_cast<const table_mapping<N> &>(mapping), traits) {
    if (size() != N)
      throw status_error(ORM_STATUS_TYPE_ERROR, "CMeta fields differ from persistent schema fields");
    for (const auto &field : mapping.declarations) {
      const auto i = find(field.member);
      bool nullable = false;
      bool defaulted = false;
      if constexpr (message_traits<Row>::enabled) {
        nullable = traits.get().nullable(i);
        defaulted = traits.get().defaulted(i);
      }
      field.validate(*fields_[i].value, nullable, defaulted);
      if (field.primary_key) {
        if (field.primary_key > key_count_ || !is_key(roles_[i]))
          throw status_error(ORM_STATUS_INVALID_ARGUMENT, "invalid schema primary key order");
        keys_[field.primary_key - 1] = i;
      }
    }
  }

  template <typename Row, std::size_t N>
  model_plan(const cmeta_data_desc &row, const table_mapping<N> &mapping, message_traits<Row>)
      : table_(mapping.name), data_(row) {
    if (row.kind != CMETA_DATA_STRUCT ||
        (row.abi_version != CMETA_DATA_DESC_REFLECTION_ABI_VERSION &&
         !(message_traits<Row>::enabled && row.abi_version == CMETA_DATA_DESC_ABI_VERSION)))
      throw status_error(ORM_STATUS_TYPE_ERROR, "model requires a reflected CMeta VALUE record");
    if (row.abi_version == CMETA_DATA_DESC_REFLECTION_ABI_VERSION)
      shape_ = *static_cast<const cmeta_data_reflection_shape *>(row.shape);
    else
      shape_.structure = *static_cast<const cmeta_data_struct_shape *>(row.shape);
    const auto &source = shape_.structure;
    if (!source.layout || source.field_count == 0 || source.field_count > capacity ||
        source.layout->field_count != source.field_count)
      throw status_error(ORM_STATUS_TYPE_ERROR, "invalid reflected model layout");
    original_ = source.fields;
    layout_ = *source.layout;
    check_name(table_, true);
    std::array<bool, capacity> assigned{};
    for (const auto &rule : mapping.columns) {
      if (rule.role < column_role::writable ||
          rule.role > column_role::insert_only)
        throw status_error(ORM_STATUS_INVALID_ARGUMENT, "invalid model column rule");
      const auto i = find(rule.member);
      if (assigned[i])
        throw status_error(ORM_STATUS_INVALID_ARGUMENT, "repeated model field rule");
      assigned[i] = true;
      const auto name = rule.name;
      check_name(name, false);
      // CMeta borrows terminated names. A mapped slice may end mid-buffer.
      // Reserve once so later aliases cannot move an earlier short string.
      if (name != original_[i].name) {
        if (aliases_.empty()) aliases_.reserve(N);
        fields_[i].name = aliases_.emplace_back(name).c_str();
      } else {
        fields_[i].name = original_[i].name;
      }
      roles_[i] = rule.role;
    }
    for (std::size_t i = 0; i < size(); ++i) {
      const char *name = assigned[i] ? fields_[i].name : original_[i].name;
      if (!assigned[i]) check_name(name, false);
      for (std::size_t j = 0; j < i; ++j)
        if (same_column(name, fields_[j].name))
          throw status_error(ORM_STATUS_INVALID_ARGUMENT, "duplicate mapped column");
      fields_[i] = original_[i];
      fields_[i].name = name;
      members_[i] = layout_.fields[i];
      members_[i].name = name;
      readers_[i] = reader_for(*fields_[i].value);
      if (is_key(roles_[i])) keys_[key_count_++] = i;
    }
    layout_.fields = members_.data();
    shape_.structure.layout = &layout_;
    shape_.structure.fields = fields_.data();
    data_.shape = row.abi_version == CMETA_DATA_DESC_REFLECTION_ABI_VERSION
        ? static_cast<const void *>(&shape_) : static_cast<const void *>(&shape_.structure);
    if (!cmeta_data_desc_valid(&data_) || !cmeta_data_value_traits_supported(&data_))
      throw status_error(ORM_STATUS_TYPE_ERROR, "invalid mapped row descriptor");
  }
  model_plan(const model_plan &) = delete;
  model_plan &operator=(const model_plan &) = delete;

  std::string_view table_name() const noexcept { return table_; }
  const cmeta_data_desc &data() const noexcept { return data_; }
  std::size_t size() const noexcept { return shape_.structure.field_count; }
  const char *name(std::size_t index) const noexcept { return fields_[index].name; }
  bool is_boolean(std::size_t index) const noexcept {
    return fields_[index].value->kind == CMETA_DATA_BOOL;
  }
  column_role role(std::size_t index) const noexcept { return roles_[index]; }
  std::size_t find(std::string_view member) const {
    for (std::size_t i = 0; i < size(); ++i)
      if (member == original_[i].name) return i;
    throw status_error(ORM_STATUS_INVALID_ARGUMENT, "unknown reflected model field");
  }
  template <typename Row, typename Member>
  std::size_t find(Member Row::*member) const {
    return member_index(shape_.structure, member);
  }
  orm_value_t read(std::size_t i, const void *row) const {
    const auto &field = fields_[i];
    return readers_[i](*field.value, static_cast<const unsigned char *>(row) + field.offset);
  }
  // A disengaged optional omits the assignment. SQL NULL is a present
  // parameter. Neither state may read the hidden native payload.
  template <typename Row>
  std::optional<orm_value_t> field_value(std::size_t i, const Row &row) const {
    const auto state = row_field_state(row, i);
    if (is_key(roles_[i]) && state != field_state::value)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "missing model key");
    if (state == field_state::absent) return std::nullopt;
    if (state == field_state::null) return orm_null();
    return read(i, std::addressof(row));
  }
  std::size_t key_count() const {
    if (!key_count_)
      throw status_error(ORM_STATUS_INVALID_STATE, "operation requires a model key");
    return key_count_;
  }
  std::size_t key_at(std::size_t i) const noexcept { return keys_[i]; }
  orm_key_part_t part(std::size_t index, orm_value_t input) const {
    return orm_key_part(view(name(index)), checked_value(index, input));
  }
  orm_value_t checked_value(std::size_t index, orm_value_t input) const {
    const auto &field = *fields_[index].value;
    const auto kind = input.kind;
    if (input.reserved != 0u)
      throw status_error(ORM_STATUS_ABI_MISMATCH, "orm_value_t.reserved must be zero");
    if (kind == ORM_VALUE_NULL)
      throw status_error(ORM_STATUS_NULL_VALUE, "model value cannot be null");
    // IDL bool and uint8 have the same C++ member type. Only the former
    // accepts integer operands as Boolean parameters, before any narrowing.
    if (field.kind == CMETA_DATA_BOOL && cmeta_data_desc_equal(&field, &cmeta_bool8_cmeta_data)) {
      if (kind == ORM_VALUE_INT64) return checked_bool8(input.data.int64_value);
      if (kind == ORM_VALUE_UINT64) return checked_bool8(input.data.uint64_value);
    }
    if (field.kind == CMETA_DATA_SINT || field.kind == CMETA_DATA_UINT) {
      if (kind != ORM_VALUE_INT64 && kind != ORM_VALUE_UINT64)
        throw status_error(ORM_STATUS_TYPE_ERROR, "model field requires an integer");
      const auto *shape = static_cast<const cmeta_data_integer_shape *>(field.shape);
      if (!shape || shape->bits < 2 || shape->bits > 64)
        throw status_error(ORM_STATUS_TYPE_ERROR, "invalid model field integer width");
      const auto sign = field.kind == CMETA_DATA_SINT;
      const auto max = UINT64_MAX >> (64u - shape->bits + (sign ? 1u : 0u));
      if (kind == ORM_VALUE_INT64 && input.data.int64_value < 0) {
        if (!sign || input.data.int64_value < -static_cast<std::int64_t>(max) - 1)
          throw status_error(ORM_STATUS_OUT_OF_RANGE, "negative model value out of range");
      } else {
        const auto n = kind == ORM_VALUE_UINT64 ? input.data.uint64_value
            : static_cast<std::uint64_t>(input.data.int64_value);
        if (n > max)
          throw status_error(ORM_STATUS_OUT_OF_RANGE, "model value out of range");
        input = sign ? orm_i64(static_cast<std::int64_t>(n)) : orm_u64(n);
      }
    } else if (!((field.kind == CMETA_DATA_BOOL && kind == ORM_VALUE_BOOLEAN) ||
                 (field.kind == CMETA_DATA_STRING && kind == ORM_VALUE_TEXT) ||
                 (field.kind == CMETA_DATA_BYTES && kind == ORM_VALUE_BLOB) ||
                 (field.kind == CMETA_DATA_FLOAT && kind == ORM_VALUE_DOUBLE))) {
      throw status_error(ORM_STATUS_TYPE_ERROR, "model field type mismatch");
    }
    return input;
  }

private:
  static void check_name(std::string_view name, bool qualified) {
    const auto status = orm_identifier_status(view(name), qualified);
    if (status != ORM_STATUS_OK)
      throw status_error(status, qualified ? "invalid model table" : "invalid model column");
  }
  std::string_view table_;
  std::vector<std::string> aliases_;
  cmeta_data_desc data_;
  cmeta_data_reflection_shape shape_{};
  cmeta_struct_desc layout_{};
  const cmeta_data_field_desc *original_ = nullptr;
  std::array<cmeta_data_field_desc, capacity> fields_{};
  std::array<cmeta_field_desc, capacity> members_{};
  std::array<column_role, capacity> roles_{};
  std::array<field_reader, capacity> readers_{};
  std::array<std::size_t, capacity> keys_{};
  std::size_t key_count_ = 0;
};

template <typename Row>
const model_plan &mapping_for() {
  if constexpr (has_model<Row>) {
    static const model_plan plan(bound_row<Row>(), model<Row>, message_traits<Row>{});
    return plan;
  } else {
    static_assert(has_model<Row>,
        "Missing ORM table mapping. Include the generated .orm.hpp or specialize "
        "orm::model<Row> with orm::table(...). For a projection use open<Row>() or project(...).");
  }
}

// Validate arguments before either an identity lookup or SQL binding. Parts
// borrow argument buffers until the caller consumes them in the same call.
template <typename... Keys>
auto checked_key_parts(const model_plan &plan, Keys &&...keys) {
  if (sizeof...(Keys) != plan.key_count())
    throw status_error(ORM_STATUS_INVALID_ARGUMENT, "wrong number of model key values");
  std::size_t rank = 0;
  return std::array<orm_key_part_t, sizeof...(Keys)>{
      plan.part(plan.key_at(rank++), value(std::forward<Keys>(keys)))...};
}
} // namespace detail
} // namespace orm
#endif
