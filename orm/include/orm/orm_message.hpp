#ifndef ORM_MESSAGE_HPP
#define ORM_MESSAGE_HPP

#include "orm.hpp"
#include <data_bind_message_plan.h>

namespace orm::detail {

inline void check_message(DataBindStatus result, const DataBindError &error) {
  if (result == DATA_BIND_OK) return;
  orm_status_t status;
  switch (result) {
    case DATA_BIND_ERR_VALIDATION: status = ORM_STATUS_VALIDATION_ERROR; break;
    case DATA_BIND_ERR_OOM: status = ORM_STATUS_OUT_OF_MEMORY; break;
    case DATA_BIND_ERR_LIMIT: status = ORM_STATUS_LIMIT_EXCEEDED; break;
    case DATA_BIND_ERR_INVALID_ARG: status = ORM_STATUS_INVALID_ARGUMENT; break;
    case DATA_BIND_ERR_SCHEMA:
    case DATA_BIND_ERR_TYPE_MISMATCH:
    case DATA_BIND_ERR_TYPE_NOT_FOUND:
    case DATA_BIND_ERR_PARSE: status = ORM_STATUS_TYPE_ERROR; break;
    default: status = ORM_STATUS_INTERNAL_ERROR; break;
  }
  std::string message = error.path;
  if (!message.empty()) message += " - ";
  message += error.message[0] ? error.message : data_bind_status_name(result);
  throw status_error(status, message.c_str());
}

// One codec per generated schema. Its immutable acquired plans outlive all
// bound descriptors and borrow only the generated provider's static metadata.
template <auto Create>
DataBind *message_codec() {
  static const auto owner = [] {
    DataBind *codec = nullptr;
    DataBindError error = DATA_BIND_ERROR_INIT;
    check_message(Create(&codec, &error), error);
    return std::unique_ptr<DataBind, decltype(&data_bind_free)>(codec, data_bind_free);
  }();
  return owner.get();
}

class message_contract {
  static constexpr auto capacity = model_plan::capacity;
  using bit = const DataBindNativeStateBinding *;
  using flags = std::array<unsigned char, capacity>;
  struct field_bits { bit present, null; bool has_default; };
public:
  message_contract(DataBind *codec, const DataBindMessageNativeArtifact *artifact) {
    DataBindError error = DATA_BIND_ERROR_INIT;
    check_message(data_bind_message_plan_acquire_generated(codec, artifact, &plan_, &error), error);
    const auto *binding = data_bind_message_plan_native_binding(plan_);
    if (!binding || !binding->data || binding->data->kind != CMETA_DATA_STRUCT)
      throw status_error(ORM_STATUS_TYPE_ERROR, "expected a native message record");
    data_ = binding->data;
    const auto &shape = *static_cast<const cmeta_data_struct_shape *>(data_->shape);
    count_ = shape.field_count;
    if (count_ > capacity)
      throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "too many ORM message fields");
    for (std::size_t i = 0; i < count_; ++i) {
      const auto name = std::string_view(shape.fields[i].name);
      bits_[i] = {find(binding->presence, binding->presence_count, name),
                  find(binding->nulls, binding->null_count, name), false};
    }
    // Optional non-nullable fields need a database default to round-trip an
    // omitted INSERT assignment. Cache the fact, not a second default value.
    for (std::size_t i = 0; i < count_; ++i) {
      DataBindSchemaField field{};
      field.size = sizeof(field);
      if (!data_bind_schema_field_at(codec, artifact->type_name, i, &field))
        throw status_error(ORM_STATUS_TYPE_ERROR, "missing logical message field");
      if (!field.has_default || !field.is_optional) continue;
      const auto *member = cmeta_data_struct_find_field(&shape, field.name);
      if (!member) throw status_error(ORM_STATUS_TYPE_ERROR, "missing defaulted member");
      bits_[member - shape.fields].has_default = true;
    }
  }
  const cmeta_data_desc &data() const noexcept { return *data_; }
  const DataBindMessagePlan *plan() const noexcept { return plan_; }
  bool nullable(std::size_t i) const noexcept { return bits_[i].null != nullptr; }
  bool defaulted(std::size_t i) const noexcept { return bits_[i].has_default; }
  void validate(const void *row, std::size_t bytes) const {
    DataBindError error = DATA_BIND_ERROR_INIT;
    check_message(data_bind_message_plan_validate_native(plan_, row, bytes, &error), error);
  }
  field_state state(const void *row, std::size_t i) const {
    const auto &b = bits_[i];
    const bool absent = b.present && !test(row, b.present);
    const bool null = test(row, b.null);
    if (absent && null)
      throw status_error(ORM_STATUS_TYPE_ERROR, "absent message field also marked NULL");
    if (absent) return field_state::absent;
    if (null) return field_state::null;
    return field_state::value;
  }
  void change(void *row, std::size_t i, field_state next) const {
    const auto &b = bits_[i];
    if ((next == field_state::absent && !b.present) ||
        (next == field_state::null && !b.null) ||
        next < field_state::absent || next > field_state::value)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "invalid message field state");
    assign(row, b.present, next != field_state::absent);
    assign(row, b.null, next == field_state::null);
  }

  // State bits are outside the CMeta value graph. Snapshot them before move
  // and copy only those declared by the generated binding, never row padding.
  flags capture(const void *row) const noexcept {
    flags result{};
    for (std::size_t i = 0; i < count_; ++i)
      result[i] = (test(row, bits_[i].present) ? 1u : 0u) |
                  (test(row, bits_[i].null) ? 2u : 0u);
    return result;
  }
  void restore(void *row, const flags &values) const noexcept {
    // Generated state bytes are separate from the live CMeta members. Start
    // with initialized storage, including when CFlow supplies raw output.
    for (std::size_t i = 0; i < count_; ++i) {
      for (auto b : {bits_[i].present, bits_[i].null})
        if (b) static_cast<unsigned char *>(row)[b->byte_offset] = 0;
    }
    for (std::size_t i = 0; i < count_; ++i) {
      if (values[i] & 1u) assign(row, bits_[i].present, true);
      if (values[i] & 2u) assign(row, bits_[i].null, true);
    }
  }
private:
  static bit find(bit fields, std::size_t n, std::string_view name) noexcept {
    for (std::size_t i = 0; i < n; ++i)
      if (name == fields[i].field_name) return &fields[i];
    return nullptr;
  }
  static bool test(const void *row, bit b) noexcept {
    return b && (static_cast<const unsigned char *>(row)[b->byte_offset] & (1u << b->bit));
  }
  static void assign(void *row, bit b, bool on) noexcept {
    if (!b) return;
    auto &byte = static_cast<unsigned char *>(row)[b->byte_offset];
    const auto mask = 1u << b->bit;
    byte = static_cast<unsigned char>(on ? byte | mask : byte & ~mask);
  }
  const DataBindMessagePlan *plan_ = nullptr;
  const cmeta_data_desc *data_ = nullptr;
  std::array<field_bits, capacity> bits_{};
  std::size_t count_ = 0;
};
} // namespace orm::detail

namespace orm {
using field_state = detail::field_state;

template <typename Row, typename Member,
          std::enable_if_t<detail::message_traits<Row>::enabled, int> = 0>
[[nodiscard]] field_state field_state_of(const Row &row, Member Row::*member) {
  const auto index = detail::member_index(detail::row_structure<Row>(), member);
  return detail::row_field_state(row, index);
}

// Only the DataBind overlay changes. The caller still owns the member value,
// including any text or bytes hidden by an absent or NULL state.
template <typename Row, typename Member,
          std::enable_if_t<detail::message_traits<Row>::enabled, int> = 0>
void set_field_state(Row &row, Member Row::*member, field_state state) {
  const auto index = detail::member_index(detail::row_structure<Row>(), member);
  detail::message_traits<Row>::get().change(std::addressof(row), index, state);
}
} // namespace orm

// Use the message name from salts-idlc --lang c --source-output. The alias
// also makes the same generated SQLite mapping usable for owning Foo_t rows.
#define ORM_DECLARE_MESSAGE(Name)                                             \
  using Name = Name##_t;                                                      \
  ORM_DECLARE_DATABIND_ROW(Name);                                            \
  template <> struct orm::detail::message_traits<Name> {                      \
    static constexpr bool enabled = true;                                     \
    static const orm::detail::message_contract &get();                        \
  }

#define ORM_BIND_MESSAGE(Name, SchemaName)                                    \
  const orm::detail::message_contract &orm::detail::message_traits<Name>::get() { \
    static const message_contract contract(                                   \
        message_codec<SchemaName##_codec_create>(), Name##_native_artifact()); \
    return contract;                                                          \
  }                                                                           \
  template <> const cmeta_data_desc &orm::row_data<Name>() {                   \
    return orm::detail::message_traits<Name>::get().data();                    \
  }

#endif
