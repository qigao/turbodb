#ifndef ORM_HPP
#define ORM_HPP

#include "orm_predicate.hpp"
#include "orm_flow.hpp"
#include "orm_runtime.h"

#include <memory>
#include <vector>

namespace orm {

enum class compare : orm_compare_t {
  eq = ORM_COMPARE_EQUAL,
  ne = ORM_COMPARE_NOT_EQUAL,
  lt = ORM_COMPARE_LESS,
  le = ORM_COMPARE_LESS_EQUAL,
  gt = ORM_COMPARE_GREATER,
  ge = ORM_COMPARE_GREATER_EQUAL,
  like = ORM_COMPARE_LIKE,
  not_like = ORM_COMPARE_NOT_LIKE
};

enum class order : orm_order_t { asc = ORM_ORDER_ASCENDING, desc = ORM_ORDER_DESCENDING };

namespace detail {
// Preserve the original C integer arguments without allowing a scoped C++
// comparison to be used as a direction, or a direction as a comparison.
template <typename Input, typename Enum>
using accepts_option = std::enable_if_t<std::is_same_v<Input, Enum> ||
    std::is_convertible_v<Input, std::underlying_type_t<Enum>>, int>;

struct association_loader;
// Multi-statement operations also bound the data retained across queries.
struct connection_limits {
  std::uint32_t parameters, predicates;
  std::uint64_t parameter_bytes, rows, bytes;
};
} // namespace detail

class config final {
public:
  template <typename Driver = std::string_view, typename = detail::text_input<Driver>>
  explicit config(const Driver &driver) : driver_(detail::text_view(driver)) {
    orm_config(&limits_);
  }
  template <typename Key = std::string_view, typename Value = std::string_view,
            typename = detail::text_input<Key>, typename = detail::text_input<Value>>
  config &option(const Key &keyword, const Value &value) & {
    options_.emplace_back(detail::text_view(keyword), detail::text_view(value));
    return *this;
  }
  config &max_result_rows(std::uint64_t value) & noexcept {
    limits_.max_result_rows = value;
    return *this;
  }
  config &max_result_bytes(std::uint64_t value) & noexcept {
    limits_.max_result_bytes = value;
    return *this;
  }
  config &max_parameters(std::uint32_t value) & noexcept {
    limits_.max_parameters = value;
    return *this;
  }
  config &max_predicates(std::uint32_t value) & noexcept {
    limits_.max_predicates = value;
    return *this;
  }
  config &max_parameter_bytes(std::uint64_t value) & noexcept {
    limits_.max_parameter_bytes = value;
    return *this;
  }
  template <typename Key = std::string_view, typename Value = std::string_view,
            typename = detail::text_input<Key>, typename = detail::text_input<Value>>
  config option(const Key &keyword, const Value &value) && {
    return std::move(option(keyword, value));
  }
  config max_result_rows(std::uint64_t value) && noexcept {
    return std::move(max_result_rows(value));
  }
  config max_result_bytes(std::uint64_t value) && noexcept {
    return std::move(max_result_bytes(value));
  }
  config max_parameters(std::uint32_t value) && noexcept {
    return std::move(max_parameters(value));
  }
  config max_predicates(std::uint32_t value) && noexcept {
    return std::move(max_predicates(value));
  }
  config max_parameter_bytes(std::uint64_t value) && noexcept {
    return std::move(max_parameter_bytes(value));
  }
private:
  friend class connection;
  std::string driver_;
  std::vector<std::pair<std::string, std::string>> options_;
  orm_config_t limits_{};
};

class transaction;

template <typename Row> class publisher final {
public:
  publisher(const publisher &) = delete;
  publisher &operator=(const publisher &) = delete;
  publisher(publisher &&other) noexcept
      : query_(std::exchange(other.query_, nullptr)),
        publisher_(std::exchange(other.publisher_, cflow_publisher{})) {}
  publisher &operator=(publisher &&other) noexcept {
    if (this != &other) {
      reset();
      query_ = std::exchange(other.query_, nullptr);
      publisher_ = std::exchange(other.publisher_, cflow_publisher{});
    }
    return *this;
  }
  ~publisher() { reset(); }
  [[nodiscard]] cflow_step next(Row &row) {
    return cflow_publisher_resume(&publisher_, nullptr, std::addressof(row));
  }
  [[nodiscard]] cflow_step next(Row &row, cflow_publish_context &context) {
    return cflow_publisher_resume(&publisher_, &context, std::addressof(row));
  }
  void cancel() noexcept {
    if (cflow_publisher_valid(&publisher_)) cflow_publisher_cancel(&publisher_);
  }
  [[nodiscard]] cflow_publisher *native_handle() noexcept { return &publisher_; }
  [[nodiscard]] flow pipe() && { return flow(query_, publisher_); }
private:
  friend class query;
  publisher(orm_query_t *query, cflow_publisher native) noexcept
      : query_(query), publisher_(native) {}
  void reset() noexcept {
    if (cflow_publisher_valid(&publisher_)) cflow_publisher_destroy(&publisher_);
    publisher_ = {};
    orm_query_destroy(query_);
    query_ = nullptr;
  }
  orm_query_t *query_ = nullptr;
  cflow_publisher publisher_{};
};

namespace detail {
// A decoded native record may own C buffers. Keep its address stable and
// invoke the bound lifecycle only when the publisher transferred a value.
template <typename Row> struct owned_row {
  static_assert(std::is_trivially_destructible_v<Row>, "expected native CMeta row storage");
  Row value{};
  owned_row() = default;
  owned_row(const owned_row &) = delete;
  owned_row &operator=(const owned_row &) = delete;
  ~owned_row() {
    if (initialized_) bound_row<Row>().storage_type->traits->destroy(&value);
  }

  auto receive(publisher<Row> &source) {
    if (initialized_) throw status_error(ORM_STATUS_INVALID_STATE, "row already initialized");
    const auto step = source.next(value);
    if (step.kind == CFLOW_STEP_ERROR) throw flow_error(step.error);
    if (step.kind == CFLOW_STEP_DONE) return step.kind;
    if (step.kind != CFLOW_STEP_VALUE && step.kind != CFLOW_STEP_VALUE_AND_DONE)
      throw flow_error("row load requires a synchronous cursor");
    initialized_ = true;
    return step.kind;
  }
private:
  bool initialized_ = false;
};
} // namespace detail

template <typename Row> class projected_selection;

template <typename Row> class row_result final {
public:
  row_result(const row_result &) = delete;
  row_result &operator=(const row_result &) = delete;
  row_result(row_result &&) noexcept = default;
  row_result &operator=(row_result &&) noexcept = default;
  [[nodiscard]] explicit operator bool() const noexcept { return row_ != nullptr; }
  [[nodiscard]] const Row &operator*() const & {
    if (!row_) throw status_error(ORM_STATUS_INVALID_STATE, "empty row result");
    return row_->value;
  }
  const Row &operator*() const && = delete;
  [[nodiscard]] const Row *operator->() const & { return std::addressof(**this); }
  const Row *operator->() const && = delete;
private:
  friend class query;
  friend class selection<Row>;
  using storage = detail::owned_row<Row>;
  explicit row_result(publisher<Row> source, bool exact) : row_(std::make_unique<storage>()) {
    const auto step = row_->receive(source);
    if (step == CFLOW_STEP_DONE) {
      if (exact) throw status_error(ORM_STATUS_CONSTRAINT, "expected one row, got none");
      row_.reset();
    } else if (exact && step == CFLOW_STEP_VALUE) {
      // A second decode can fail. Keep that error distinct from a second value.
      auto extra = std::make_unique<storage>();
      if (extra->receive(source) != CFLOW_STEP_DONE)
        throw status_error(ORM_STATUS_CONSTRAINT, "expected one row, got several");
    }
  }
  std::unique_ptr<storage> row_;
};

class query final {
public:
  query(const query &) = delete;
  query &operator=(const query &) = delete;
  query(query &&other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  query &operator=(query &&other) noexcept {
    if (this != &other) {
      orm_query_destroy(handle_);
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }
  ~query() { orm_query_destroy(handle_); }

  void close() {
    if (handle_ == nullptr) return;
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(orm_query_close(handle_, &error), error);
  }

  template <typename Name = std::string_view, typename = detail::text_input<Name>>
  query &column(const Name &name) & {
    call([&](orm_error_t *e) {
      return orm_query_add_column(handle_, detail::view(name), e);
    });
    return *this;
  }
  query &all() & {
    call([&](orm_error_t *e) { return orm_query_select_all(handle_, e); });
    return *this;
  }
  query &all_rows() & {
    call([&](orm_error_t *e) { return orm_query_all_rows(handle_, e); });
    return *this;
  }
  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>>
  query &set(const Name &name, T &&input) & {
    return assign(detail::view(name), ORM_ASSIGN_SET, detail::value(std::forward<T>(input)));
  }
  template <typename Name = std::string_view, typename T = int, typename = detail::text_input<Name>,
            detail::numeric_member<T> = 0, typename = detail::encoded_value<T>>
  query &increment(const Name &name, T amount = 1) & {
    return assign(detail::view(name), ORM_ASSIGN_ADD, detail::value(amount));
  }
  template <typename Name = std::string_view, typename T = int, typename = detail::text_input<Name>,
            detail::numeric_member<T> = 0, typename = detail::encoded_value<T>>
  query &decrement(const Name &name, T amount = 1) & {
    return assign(detail::view(name), ORM_ASSIGN_SUBTRACT, detail::value(amount));
  }
  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>>
  query &where(const Name &name, T &&input) & {
    return where(name, compare::eq, std::forward<T>(input));
  }
  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>, typename Op = compare,
            detail::accepts_option<Op, compare> = 0>
  query &where(const Name &name, Op comparison, T &&input) & {
    const orm_value_t encoded = detail::value(std::forward<T>(input));
    call([&](orm_error_t *e) {
      return orm_query_where(handle_, detail::view(name), static_cast<orm_compare_t>(comparison), encoded, e);
    });
    return *this;
  }
  query &where_key(const orm_key_part_t *parts, std::uint32_t count) & {
    call([&](orm_error_t *e) {
      return orm_query_where_key(handle_, parts, count, e);
    });
    return *this;
  }
  template <typename T, typename = detail::encoded_value<T>>
  query &bind(T &&input) & {
    const orm_value_t encoded = detail::value(std::forward<T>(input));
    call([&](orm_error_t *e) { return orm_query_bind(handle_, encoded, e); });
    return *this;
  }
  query &limit(std::uint64_t value) & {
    call([&](orm_error_t *e) { return orm_query_set_limit(handle_, value, e); });
    return *this;
  }
  query &offset(std::uint64_t value) & {
    call([&](orm_error_t *e) { return orm_query_set_offset(handle_, value, e); });
    return *this;
  }
  template <typename Name = std::string_view, typename = detail::text_input<Name>,
            typename Direction = order, detail::accepts_option<Direction, order> = 0>
  query &order_by(const Name &name, Direction direction = order::asc) & {
    call([&](orm_error_t *e) {
      return orm_query_order_by(handle_, detail::view(name), static_cast<orm_order_t>(direction), e);
    });
    return *this;
  }
  template <typename Name = std::string_view, typename = detail::text_input<Name>,
            typename Direction = order, detail::accepts_option<Direction, order> = 0>
  query &then_by(const Name &name, Direction direction = order::asc) & {
    call([&](orm_error_t *e) {
      return orm_query_then_by(handle_, detail::view(name), static_cast<orm_order_t>(direction), e);
    });
    return *this;
  }
  query &distinct() & {
    call([&](orm_error_t *e) { return orm_query_distinct(handle_, e); });
    return *this;
  }

  // Return an owning value for temporary chains, including chains saved
  // across statements. Named queries still require an explicit final move.
  template <typename Name = std::string_view, typename = detail::text_input<Name>>
  query column(const Name &name) && { return std::move(column(name)); }
  query all() && { return std::move(all()); }
  query all_rows() && { return std::move(all_rows()); }
  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>>
  query set(const Name &name, T &&input) && {
    return std::move(set(name, std::forward<T>(input)));
  }
  template <typename Name = std::string_view, typename T = int, typename = detail::text_input<Name>,
            detail::numeric_member<T> = 0, typename = detail::encoded_value<T>>
  query increment(const Name &name, T amount = 1) && {
    return std::move(increment(name, amount));
  }
  template <typename Name = std::string_view, typename T = int, typename = detail::text_input<Name>,
            detail::numeric_member<T> = 0, typename = detail::encoded_value<T>>
  query decrement(const Name &name, T amount = 1) && {
    return std::move(decrement(name, amount));
  }
  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>>
  query where(const Name &name, T &&input) && {
    return std::move(where(name, std::forward<T>(input)));
  }
  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>, typename Op = compare,
            detail::accepts_option<Op, compare> = 0>
  query where(const Name &name, Op comparison, T &&input) && {
    return std::move(where(name, comparison, std::forward<T>(input)));
  }
  query where_key(const orm_key_part_t *parts, std::uint32_t count) && {
    return std::move(where_key(parts, count));
  }
  template <typename T, typename = detail::encoded_value<T>>
  query bind(T &&input) && { return std::move(bind(std::forward<T>(input))); }
  query limit(std::uint64_t value) && { return std::move(limit(value)); }
  query offset(std::uint64_t value) && { return std::move(offset(value)); }
  template <typename Name = std::string_view, typename = detail::text_input<Name>,
            typename Direction = order, detail::accepts_option<Direction, order> = 0>
  query order_by(const Name &name, Direction direction = order::asc) && {
    return std::move(order_by(name, direction));
  }
  template <typename Name = std::string_view, typename = detail::text_input<Name>,
            typename Direction = order, detail::accepts_option<Direction, order> = 0>
  query then_by(const Name &name, Direction direction = order::asc) && {
    return std::move(then_by(name, direction));
  }
  query distinct() && { return std::move(distinct()); }

  template <typename Row>
  [[nodiscard]] publisher<Row> open(const cmeta_data_desc &row_shape) && {
    return open_admitted<Row>(detail::checked_row<Row>(row_shape));
  }
  template <typename Row>
  [[nodiscard]] publisher<Row> open() && {
    return std::move(*this).open<Row>(detail::required_row_data<Row>());
  }
  [[nodiscard]] publisher<orm_command_result_t> execute() && {
    cflow_publisher native{};
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(orm_query_open_command_flow(handle_, &native, &error), error);
    return publisher<orm_command_result_t>(std::exchange(handle_, nullptr), native);
  }
  template <typename Row>
  [[nodiscard]] publisher<Row> open_async(const cmeta_data_desc &row_shape,
                                         const orm_async_config_t &async_config) && {
    return open_admitted<Row>(detail::checked_row<Row>(row_shape), nullptr, &async_config);
  }
  template <typename Row>
  [[nodiscard]] publisher<Row> open_async(const orm_async_config_t &async_config) && {
    return std::move(*this).open_async<Row>(detail::required_row_data<Row>(), async_config);
  }
  template <typename Row>
  [[nodiscard]] publisher<Row> open(transaction &owner) && {
    return std::move(*this).open<Row>(owner, detail::required_row_data<Row>());
  }
  template <typename Row>
  [[nodiscard]] publisher<Row> open(transaction &owner,
                                 const cmeta_data_desc &row_shape) && {
    return open_admitted<Row>(detail::checked_row<Row>(row_shape), &owner);
  }
  [[nodiscard]] publisher<orm_command_result_t> execute(transaction &owner) &&;

  // Explicit queries use the same bound DTO labels and lifecycle as open<Row>().
  // A table mapping only supplies physical names through select<Row>().
  template <typename Row, std::enable_if_t<detail::has_row_data<Row>, int> = 0>
  [[nodiscard]] row_result<Row> first() && {
    return row_result<Row>(std::move(*this).open<Row>(), false);
  }
  template <typename Row, std::enable_if_t<detail::has_row_data<Row>, int> = 0>
  [[nodiscard]] row_result<Row> first(transaction &tx) && {
    return row_result<Row>(std::move(*this).open<Row>(tx), false);
  }
  template <typename Row, std::enable_if_t<detail::has_row_data<Row>, int> = 0>
  [[nodiscard]] row_result<Row> one() && {
    return row_result<Row>(std::move(*this).open<Row>(), true);
  }
  template <typename Row, std::enable_if_t<detail::has_row_data<Row>, int> = 0>
  [[nodiscard]] row_result<Row> one(transaction &tx) && {
    return row_result<Row>(std::move(*this).open<Row>(tx), true);
  }
  template <typename Row, std::enable_if_t<detail::has_row_data<Row>, int> = 0>
  [[nodiscard]] bool exists() && {
    return static_cast<bool>(std::move(*this).first<Row>());
  }
  template <typename Row, std::enable_if_t<detail::has_row_data<Row>, int> = 0>
  [[nodiscard]] bool exists(transaction &tx) && {
    return static_cast<bool>(std::move(*this).first<Row>(tx));
  }
  [[nodiscard]] std::uint64_t affected() &&;
  [[nodiscard]] std::uint64_t affected(transaction &tx) &&;
  [[nodiscard]] orm_query_t *native_handle() noexcept { return handle_; }
private:
  friend class connection;
  template <typename Row> friend class selection;
  template <typename Row> friend class patch_command;
  template <typename...> friend class relation;
  template <typename Row>
  publisher<Row> open_admitted(const cmeta_data_desc &data, transaction *owner = nullptr,
                               const orm_async_config_t *async = nullptr);
  explicit query(orm_query_t *handle) noexcept : handle_(handle) {}
  query &assign(vstr column, orm_assignment_op_t operation, orm_value_t input) {
    call([&](orm_error_t *error) {
      return operation == ORM_ASSIGN_SET
          ? orm_query_set(handle_, column, input, error)
          : orm_query_adjust(handle_, column, operation, input, error);
    });
    return *this;
  }
  template <typename Conditions>
  void where_group(const Conditions &terms) {
    call([&](orm_error_t *error) {
      return orm_query_where_group(handle_, terms.data(),
                                   static_cast<std::uint32_t>(terms.size()), error);
    });
  }
  template <typename F> void call(F &&function) {
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(function(&error), error);
  }
  orm_query_t *handle_ = nullptr;
};

namespace detail {
template <typename Read>
void bind_key(query &out, const model_plan &plan, Read read) {
  std::array<orm_key_part_t, model_plan::capacity> parts;
  const auto count = plan.key_count();
  for (std::size_t i = 0; i < count; ++i) {
    const auto field = plan.key_at(i);
    parts[i] = plan.part(field, read(i, field));
  }
  // The C plan copies the entire key atomically, including borrowed buffers.
  out.where_key(parts.data(), static_cast<std::uint32_t>(count));
}

template <typename... Keys>
void bind_key_values(query &out, const model_plan &plan, Keys &&...keys) {
  const auto parts = checked_key_parts(plan, std::forward<Keys>(keys)...);
  out.where_key(parts.data(), static_cast<std::uint32_t>(parts.size()));
}
} // namespace detail

template <typename Row> class selection final {
  template <typename Name, typename = detail::text_input<Name>>
  static std::size_t order_index(const Name &member) {
    return plan().find(detail::text_view(member));
  }
  template <typename Member, std::enable_if_t<std::is_object_v<Member>, int> = 0>
  static std::size_t order_index(Member Row::*member) { return plan().find(member); }
  template <typename Key>
  using order_key = decltype(order_index(std::declval<const Key &>()));
public:
  template <std::size_t N>
  selection &where(const predicate<Row, N> &expression) & {
    query_.where_group(expression.borrow());
    return *this;
  }
  template <std::size_t N>
  selection where(const predicate<Row, N> &expression) && {
    return std::move(where(expression));
  }
  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>>
  selection &where(const Name &member, T &&input) & {
    return where(member, compare::eq, std::forward<T>(input));
  }
  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>, typename Op = compare,
            detail::accepts_option<Op, compare> = 0>
  selection &where(const Name &member, Op op, T &&input) & {
    query_.where(plan().name(plan().find(detail::text_view(member))), op, std::forward<T>(input));
    return *this;
  }
  template <typename Member, typename T, detail::accepts_field<Member, T> = 0>
  selection &where(Member Row::*member, T &&input) & {
    return where(orm::field(member) == std::forward<T>(input));
  }
  template <typename... Keys>
  selection &where_key(Keys &&...keys) & {
    detail::bind_key_values(query_, plan(), std::forward<Keys>(keys)...);
    return *this;
  }
  template <typename Key = std::string_view, typename = order_key<Key>,
            typename Direction = order, detail::accepts_option<Direction, order> = 0>
  selection &order_by(const Key &member, Direction direction = order::asc) & {
    query_.order_by(plan().name(order_index(member)), direction);
    return *this;
  }
  template <typename Key = std::string_view, typename = order_key<Key>,
            typename Direction = order, detail::accepts_option<Direction, order> = 0>
  selection &then_by(const Key &member, Direction direction = order::asc) & {
    query_.then_by(plan().name(order_index(member)), direction);
    return *this;
  }
  selection &distinct() & { query_.distinct(); return *this; }
  selection &limit(std::uint64_t n) & { query_.limit(n); return *this; }
  selection &offset(std::uint64_t n) & { query_.offset(n); return *this; }

  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>>
  selection where(const Name &member, T &&input) && {
    return std::move(where(member, std::forward<T>(input)));
  }
  template <typename Member, typename T, detail::accepts_field<Member, T> = 0>
  selection where(Member Row::*member, T &&input) && {
    return std::move(where(member, std::forward<T>(input)));
  }
  template <typename T, typename Name = std::string_view, typename = detail::encoded_value<T>,
            typename = detail::text_input<Name>, typename Op = compare,
            detail::accepts_option<Op, compare> = 0>
  selection where(const Name &member, Op op, T &&input) && {
    return std::move(where(member, op, std::forward<T>(input)));
  }
  template <typename... Keys>
  selection where_key(Keys &&...keys) && {
    return std::move(where_key(std::forward<Keys>(keys)...));
  }
  template <typename Key = std::string_view, typename = order_key<Key>,
            typename Direction = order, detail::accepts_option<Direction, order> = 0>
  selection order_by(const Key &member, Direction direction = order::asc) && {
    return std::move(order_by(member, direction));
  }
  template <typename Key = std::string_view, typename = order_key<Key>,
            typename Direction = order, detail::accepts_option<Direction, order> = 0>
  selection then_by(const Key &member, Direction direction = order::asc) && {
    return std::move(then_by(member, direction));
  }
  selection distinct() && { return std::move(distinct()); }
  selection limit(std::uint64_t n) && { return std::move(limit(n)); }
  selection offset(std::uint64_t n) && { return std::move(offset(n)); }

  [[nodiscard]] publisher<Row> open() && {
    return query_.open_admitted<Row>(plan().data());
  }
  [[nodiscard]] publisher<Row> open(transaction &owner) && {
    return query_.open_admitted<Row>(plan().data(), &owner);
  }
  [[nodiscard]] publisher<Row> open_async(const orm_async_config_t &async) && {
    return query_.open_admitted<Row>(plan().data(), nullptr, &async);
  }
  [[nodiscard]] row_result<Row> first() && { return row_result<Row>(std::move(*this).open(), false); }
  [[nodiscard]] row_result<Row> first(transaction &tx) && {
    return row_result<Row>(std::move(*this).open(tx), false);
  }
  [[nodiscard]] row_result<Row> one() && { return row_result<Row>(std::move(*this).open(), true); }
  [[nodiscard]] row_result<Row> one(transaction &tx) && {
    return row_result<Row>(std::move(*this).open(tx), true);
  }
  [[nodiscard]] bool exists() && { return static_cast<bool>(std::move(*this).first()); }
  [[nodiscard]] bool exists(transaction &tx) && { return static_cast<bool>(std::move(*this).first(tx)); }
private:
  friend class connection;
  friend struct detail::association_loader;
  friend class session;
  static const detail::model_plan &plan() { return detail::mapping_for<Row>(); }
  selection(query source, orm_connection_t *origin) : query_(std::move(source)), origin_(origin) {
    const auto &mapping = plan();
    for (std::size_t i = 0; i < mapping.size(); ++i)
      query_.column(mapping.name(i));
  }
  query query_;
  orm_connection_t *origin_; // Identity only. The C query retains its connection.
};

namespace detail {
inline std::uint64_t affected_rows(publisher<orm_command_result_t> command) {
  orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
  const auto step = command.next(result);
  if (step.kind == CFLOW_STEP_ERROR) throw flow_error(step.error);
  if (step.kind != CFLOW_STEP_VALUE_AND_DONE)
    throw flow_error("expected a synchronous command result");
  return result.affected_rows;
}
} // namespace detail

inline std::uint64_t query::affected() && {
  return detail::affected_rows(std::move(*this).execute());
}
inline std::uint64_t query::affected(transaction &tx) && {
  return detail::affected_rows(std::move(*this).execute(tx));
}

// Keep assignment and key policies intact after construction.
class model_command final {
public:
  [[nodiscard]] publisher<orm_command_result_t> execute() && {
    return std::move(query_).execute();
  }
  [[nodiscard]] publisher<orm_command_result_t> execute(transaction &owner) && {
    return std::move(query_).execute(owner);
  }
  [[nodiscard]] std::uint64_t affected() && {
    return std::move(query_).affected();
  }
  [[nodiscard]] std::uint64_t affected(transaction &tx) && {
    return std::move(query_).affected(tx);
  }
private:
  friend class connection;
  friend class unit_of_work;
  explicit model_command(query source) : query_(std::move(source)) {}
  query query_;
};

template <typename Row> class patch_command final {
public:
  // Guards are independent of assignments. A database-maintained revision
  // can be compared even though the mapping forbids assigning it.
  template <typename Member, typename T, detail::accepts_field<Member, T> = 0>
  patch_command &expect(Member Row::*member, T &&input) & {
    const auto &plan = detail::mapping_for<Row>();
    const auto i = plan.find(member);
    if (expected_[i])
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "repeated patch expectation");
    query_.where(plan.name(i), ORM_COMPARE_EQUAL,
                 detail::field_value<Member>(plan, i, std::forward<T>(input)));
    expected_[i] = true;
    return *this;
  }
  template <typename Member, typename T, detail::accepts_field<Member, T> = 0>
  patch_command expect(Member Row::*member, T &&input) && {
    return std::move(expect(member, std::forward<T>(input)));
  }
  template <typename Member, typename T, detail::accepts_field<Member, T> = 0>
  patch_command &where(Member Row::*member, compare op, T &&input) & {
    const auto &plan = detail::mapping_for<Row>();
    const auto i = plan.find(member);
    if (op < compare::eq || op > compare::not_like)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "invalid patch comparison");
    if ((op == compare::like || op == compare::not_like) && !detail::text_field<Member>)
      throw status_error(ORM_STATUS_TYPE_ERROR, "LIKE requires a text field");
    if (op != compare::eq && op != compare::ne &&
        (plan.is_boolean(i) || detail::bytes_field<Member>))
      throw status_error(ORM_STATUS_TYPE_ERROR, "field only supports equality comparisons");
    query_.where(plan.name(i), op, detail::field_value<Member>(plan, i, std::forward<T>(input)));
    return *this;
  }
  template <typename Member, typename T, detail::accepts_field<Member, T> = 0>
  patch_command where(Member Row::*member, compare op, T &&input) && {
    return std::move(where(member, op, std::forward<T>(input)));
  }
  template <typename Member, typename T, detail::accepts_field<Member, T> = 0>
  patch_command &set(Member Row::*member, T &&input) & {
    return assign(member, ORM_ASSIGN_SET, std::forward<T>(input));
  }
  template <typename Member, typename T, detail::accepts_field<Member, T> = 0>
  patch_command set(Member Row::*member, T &&input) && {
    return std::move(set(member, std::forward<T>(input)));
  }
  template <typename Member, typename T = int, detail::numeric_member<Member> = 0,
            detail::accepts_field<Member, T> = 0>
  patch_command &increment(Member Row::*member, T amount = 1) & {
    return assign(member, ORM_ASSIGN_ADD, amount);
  }
  template <typename Member, typename T = int, detail::numeric_member<Member> = 0,
            detail::accepts_field<Member, T> = 0>
  patch_command increment(Member Row::*member, T amount = 1) && {
    return std::move(increment(member, amount));
  }
  template <typename Member, typename T = int, detail::numeric_member<Member> = 0,
            detail::accepts_field<Member, T> = 0>
  patch_command &decrement(Member Row::*member, T amount = 1) & {
    return assign(member, ORM_ASSIGN_SUBTRACT, amount);
  }
  template <typename Member, typename T = int, detail::numeric_member<Member> = 0,
            detail::accepts_field<Member, T> = 0>
  patch_command decrement(Member Row::*member, T amount = 1) && {
    return std::move(decrement(member, amount));
  }
  [[nodiscard]] publisher<orm_command_result_t> execute() && {
    check_assignments();
    return std::move(query_).execute();
  }
  [[nodiscard]] publisher<orm_command_result_t> execute(transaction &owner) && {
    check_assignments();
    return std::move(query_).execute(owner);
  }
  [[nodiscard]] std::uint64_t affected() && {
    return detail::affected_rows(std::move(*this).execute());
  }
  [[nodiscard]] std::uint64_t affected(transaction &tx) && {
    return detail::affected_rows(std::move(*this).execute(tx));
  }
private:
  friend class connection;
  explicit patch_command(query command) : query_(std::move(command)) {}
  template <typename Member, typename T>
  patch_command &assign(Member Row::*member, orm_assignment_op_t operation, T &&input) {
    const auto &plan = detail::mapping_for<Row>();
    const auto i = plan.find(member);
    if (plan.role(i) != column_role::writable)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "field excluded from UPDATE");
    if (assigned_[i])
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "repeated patch field");
    if (operation != ORM_ASSIGN_SET && plan.is_boolean(i))
      throw status_error(ORM_STATUS_TYPE_ERROR, "Boolean fields do not support arithmetic");
    query_.assign(detail::view(plan.name(i)), operation,
                  detail::field_value<Member>(plan, i, std::forward<T>(input)));
    assigned_[i] = true;
    return *this;
  }
  void check_assignments() const {
    for (bool assigned : assigned_) if (assigned) return;
    throw status_error(ORM_STATUS_INVALID_STATE, "empty model patch");
  }
  query query_;
  std::array<bool, detail::model_plan::capacity> assigned_{};
  std::array<bool, detail::model_plan::capacity> expected_{};
};

class connection final {
public:
  using connector = orm_status_t(ORM_C_CALL *)(
      const orm_config_t *, orm_connection_t **, orm_error_t *);

  explicit connection(const config &configuration)
      : connection(configuration, orm_connect) {}
  connection(const config &configuration, connector connect) {
    if (connect == nullptr)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT,
                         "connection connector is null");
    initialize(configuration, connect);
  }
  connection(const connection &) = delete;
  connection &operator=(const connection &) = delete;
  connection(connection &&other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)), limits_(other.limits_) {}
  connection &operator=(connection &&other) noexcept {
    if (this != &other) {
      orm_disconnect(handle_);
      handle_ = std::exchange(other.handle_, nullptr);
      limits_ = other.limits_;
    }
    return *this;
  }
  ~connection() { orm_disconnect(handle_); }
  void close() {
    if (handle_ == nullptr) return;
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(orm_connection_close(handle_, &error), error);
  }
  [[nodiscard]] orm_connection_t *native_handle() noexcept { return handle_; }
  template <typename Name = std::string_view, typename = detail::text_input<Name>>
  [[nodiscard]] query select(const Name &table) {
    return make(orm_query_create, detail::view(table));
  }
  template <typename Name = std::string_view, typename = detail::text_input<Name>>
  [[nodiscard]] query insert(const Name &table) {
    return make(orm_insert, detail::view(table));
  }
  template <typename Name = std::string_view, typename = detail::text_input<Name>>
  [[nodiscard]] query update(const Name &table) {
    return make(orm_update, detail::view(table));
  }
  template <typename Name = std::string_view, typename = detail::text_input<Name>>
  [[nodiscard]] query remove(const Name &table) {
    return make(orm_delete, detail::view(table));
  }
  template <typename Row>
  [[nodiscard]] selection<Row> select() {
    return selection<Row>(select(detail::mapping_for<Row>().table_name()), handle_);
  }
  template <typename Row>
  [[nodiscard]] relation<Row> from();
  template <typename Row, std::enable_if_t<detail::has_model<Row>, int> = 0>
  [[nodiscard]] model_command insert(const Row &row) {
    return write(row, false);
  }
  template <typename Row, std::enable_if_t<detail::has_model<Row>, int> = 0>
  [[nodiscard]] model_command update(const Row &row) {
    return write(row, true);
  }
  // A partial assignment cannot satisfy a whole-message ValidationPlan.
  template <typename Row, typename... Keys,
            std::enable_if_t<!detail::message_traits<Row>::enabled, int> = 0>
  [[nodiscard]] patch_command<Row> patch(Keys &&...keys) {
    const auto &plan = detail::mapping_for<Row>();
    auto command = update(plan.table_name());
    detail::bind_key_values(command, plan, std::forward<Keys>(keys)...);
    return patch_command<Row>(std::move(command));
  }
  template <typename Row, typename... Keys>
  [[nodiscard]] model_command remove(Keys &&...keys) {
    return remove_by_key<Row>(detail::checked_key_parts(detail::mapping_for<Row>(),
                                                       std::forward<Keys>(keys)...));
  }
  template <typename Sql = std::string_view, typename = detail::text_input<Sql>>
  [[nodiscard]] query raw(const Sql &sql) { return make(orm_raw, detail::view(sql)); }
  [[nodiscard]] transaction begin(
      orm_isolation_t isolation = ORM_ISOLATION_SERIALIZABLE);
private:
  friend class runtime;
  friend struct detail::association_loader;
  friend class unit_of_work;
  friend class session;
  template <typename Row, std::size_t N>
  model_command remove_by_key(const std::array<orm_key_part_t, N> &parts) {
    auto command = remove(detail::mapping_for<Row>().table_name());
    command.where_key(parts.data(), static_cast<std::uint32_t>(N));
    return model_command(std::move(command));
  }
  template <typename Row, typename Charge = std::nullptr_t>
  model_command write(const Row &row, bool updating, Charge charge = nullptr) {
    const auto &plan = detail::mapping_for<Row>();
    detail::validate_row(row);
    auto command = updating ? update(plan.table_name()) : insert(plan.table_name());
    if (updating)
      detail::bind_key(command, plan, [&](std::size_t, std::size_t field) {
        return plan.field_value(field, row).value();
      });
    bool assigned = false;
    for (std::size_t i = 0; i < plan.size(); ++i) {
      const auto role = plan.role(i);
      if (role == column_role::writable ||
          (!updating && (role == column_role::key || role == column_role::insert_only))) {
        const auto value = plan.field_value(i, row);
        if (!value) continue;
        // Charge the exact retained value before the C plan copies the buffer.
        if constexpr (!std::is_same_v<Charge, std::nullptr_t>) charge(*value);
        command.set(plan.name(i), *value);
        assigned = true;
      }
    }
    if (!assigned)
      throw status_error(ORM_STATUS_INVALID_STATE, "model has no writable columns for operation");
    return model_command(std::move(command));
  }
  connection(orm_runtime_t *owner, const config &configuration) {
    initialize(configuration, [owner](const orm_config_t *cfg,
                                      orm_connection_t **out, orm_error_t *error) {
      return orm_runtime_connect(owner, cfg, out, error);
    });
  }
  template <typename Connect>
  void initialize(const config &configuration, Connect connect) {
    if (configuration.options_.size() > UINT32_MAX)
      throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "too many ORM connection options");
    std::vector<orm_option_t> options;
    options.reserve(configuration.options_.size());
    for (const auto &entry : configuration.options_)
      options.push_back({detail::view(entry.first), detail::view(entry.second)});
    orm_config_t native = configuration.limits_;
    native.driver = detail::view(configuration.driver_);
    native.options = options.empty() ? nullptr : options.data();
    native.option_count = static_cast<std::uint32_t>(options.size());
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(connect(&native, &handle_, &error), error);
    if (!handle_)
      throw status_error(ORM_STATUS_INTERNAL_ERROR, "connector returned success without a connection");
    limits_ = {native.max_parameters, native.max_predicates, native.max_parameter_bytes,
               native.max_result_rows, native.max_result_bytes};
  }
  using factory = orm_status_t(ORM_C_CALL *)(orm_connection_t *,
      vstr, orm_query_t **, orm_error_t *);
  query make(factory function, vstr input) {
    orm_query_t *output = nullptr;
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(function(handle_, input, &output, &error), error);
    return query(output);
  }
  orm_connection_t *handle_ = nullptr;
  detail::connection_limits limits_{};
};

// Each connection retains its own runtime dependent and plugin lease in C.
class runtime final {
public:
  runtime() : runtime(default_config()) {}
  explicit runtime(const orm_runtime_config_t &configuration) {
    orm_error_t error;
    orm_error_init(&error);
    orm_runtime_t *native = nullptr;
    detail::check_status(orm_runtime_create(&configuration, &native, &error), error);
    handle_.reset(native);
  }
  template <typename Id = std::string_view, typename Path = std::string_view,
            typename = detail::text_input<Id>, typename = detail::text_input<Path>>
  void load_driver(const Id &id, const Path &absolute_path) {
    orm_driver_load_config_t load{};
    load.struct_size = sizeof(load);
    load.abi_version = ORM_RUNTIME_ABI_VERSION;
    load.expected_driver_id = detail::view(id);
    load.module_path = detail::view(absolute_path);
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(orm_runtime_load_driver(handle_.get(), &load, &error), error);
  }
  [[nodiscard]] connection connect(const config &configuration) {
    return connection(handle_.get(), configuration);
  }
  void close() {
    if (!handle_) return;
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(orm_runtime_close(handle_.get(), &error), error);
  }
  [[nodiscard]] orm_runtime_t *native_handle() noexcept { return handle_.get(); }
private:
  static orm_runtime_config_t default_config() {
    orm_runtime_config_t configuration;
    orm_runtime_config_init(&configuration);
    return configuration;
  }
  std::unique_ptr<orm_runtime_t, decltype(&orm_runtime_release)> handle_{
      nullptr, &orm_runtime_release};
};

class transaction final {
public:
  transaction(const transaction &) = delete;
  transaction &operator=(const transaction &) = delete;
  transaction(transaction &&other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  transaction &operator=(transaction &&other) noexcept {
    if (this != &other) {
      orm_transaction_destroy(handle_);
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }
  ~transaction() { orm_transaction_destroy(handle_); }
  void commit() { invoke(orm_transaction_commit); }
  void rollback() { invoke(orm_transaction_rollback); }
  void close() { invoke(orm_transaction_close); }
  [[nodiscard]] orm_transaction_t *native_handle() noexcept { return handle_; }
private:
  friend class connection;
  friend class query;
  explicit transaction(orm_transaction_t *handle) noexcept : handle_(handle) {}
  using operation = orm_status_t(ORM_C_CALL *)(orm_transaction_t *, orm_error_t *);
  void invoke(operation function) {
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(function(handle_, &error), error);
  }
  orm_transaction_t *handle_ = nullptr;
};

inline transaction connection::begin(orm_isolation_t isolation) {
  orm_transaction_t *output = nullptr;
  orm_error_t error;
  orm_error_init(&error);
  detail::check_status(orm_transaction_begin(handle_, isolation, &output, &error), error);
  return transaction(output);
}

template <typename Row>
publisher<Row> query::open_admitted(const cmeta_data_desc &data, transaction *owner,
                                    const orm_async_config_t *async) {
  orm_flow_config_t config;
  cflow_publisher native{};
  call([&](orm_error_t *error) {
    if constexpr (detail::message_traits<Row>::enabled) {
      if (owner && !owner->handle_)
        throw status_error(ORM_STATUS_INVALID_STATE, "message transaction is empty");
      const auto &canonical = detail::bound_row<Row>();
      orm_flow_config(&config, &canonical);
      return orm_query_open_message_flow(handle_, owner ? owner->handle_ : nullptr,
          &config, detail::message_traits<Row>::get().plan(),
          &canonical == &data ? nullptr : &data, async, &native, error);
    }
    orm_flow_config(&config, &data);
    if (owner)
      return orm_query_open_flow_in_transaction(handle_, owner->handle_, &config, &native, error);
    if (async)
      return orm_query_open_async_flow(handle_, &config, async, &native, error);
    return orm_query_open_flow(handle_, &config, &native, error);
  });
  return publisher<Row>(std::exchange(handle_, nullptr), native);
}

inline publisher<orm_command_result_t> query::execute(transaction &owner) && {
  cflow_publisher native{};
  orm_error_t error;
  orm_error_init(&error);
  detail::check_status(orm_query_open_command_flow_in_transaction(
                    handle_, owner.handle_, &native, &error), error);
  return publisher<orm_command_result_t>(std::exchange(handle_, nullptr), native);
}

} // namespace orm

#include "orm_projection.hpp"

#endif
