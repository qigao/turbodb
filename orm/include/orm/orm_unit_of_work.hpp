#ifndef ORM_UNIT_OF_WORK_HPP
#define ORM_UNIT_OF_WORK_HPP

#include "orm.hpp"

#include <cmath>
#include <iterator>
#include <map>
#include <optional>
#include <variant>

namespace orm {

namespace detail {
template <typename Range, typename = void>
inline constexpr bool insert_range = false;
template <typename Range>
inline constexpr bool insert_range<Range, std::void_t<
    decltype(std::size(std::declval<const Range &>())),
    decltype(*std::begin(std::declval<const Range &>())),
    decltype(std::end(std::declval<const Range &>()))>> =
    has_model<std::remove_cv_t<std::remove_reference_t<decltype(*std::begin(std::declval<const Range &>()))>>>;
} // namespace detail

// Single owner, synchronous and single-use. Only track() borrows a caller's
// row. The connection and those lvalues must remain stable until commit or
// discard. No transaction or cursor is held during editing.
class unit_of_work final {
  friend class session;
  // A mapped field has one storage kind. Text and BLOB both compare their
  // explicit byte sequences. Never compare native padding or buffer pointers.
  using scalar = std::variant<std::monostate, std::int64_t, std::uint64_t, double,
                              bool, std::string_view>;
  using identity = std::pair<std::string_view, std::vector<scalar>>;
  struct snapshot {
    std::string bytes;
    orm_value_t saved;
    explicit snapshot(orm_value_t value) : saved(detail::save_parameter(value, bytes)) {}
    orm_value_t borrow() const noexcept { return detail::borrow_parameter(saved, bytes); }
  };
  using original = std::optional<snapshot>; // empty means absent
  struct tracked {
    void *row;
    const detail::model_plan *plan;
    void (*scan)(tracked &);
    std::vector<original> before;
    // Values borrow the current row only during synchronous commit.
    std::vector<std::pair<std::size_t, orm_value_t>> changes;
  };
  using operation = std::variant<tracked, model_command>;

public:
  explicit unit_of_work(connection &db)
      : db_(db), origin_(db.native_handle()), remaining_(db.limits_.bytes) {
    check_open();
  }
  unit_of_work(const unit_of_work &) = delete;
  unit_of_work &operator=(const unit_of_work &) = delete;

  template <typename Row, std::enable_if_t<detail::has_model<Row> && !std::is_const_v<Row>, int> = 0>
  void track(Row &row) {
    check_room();
    const auto &plan = detail::mapping_for<Row>();
    const auto count = plan.key_count();
    detail::validate_row(row);
    auto remaining = remaining_;
    charge(remaining, sizeof(Row));
    tracked item{std::addressof(row), &plan, scan<Row>, {}, {}};
    item.before.resize(plan.size());
    for (std::size_t i = 0; i < plan.size(); ++i) {
      const auto value = plan.field_value(i, row);
      if (!value) continue;
      charge_value(remaining, *value);
      item.before[i].emplace(*value);
    }
    // Index views borrow only the fully sized snapshot vector. Its allocation
    // stays fixed when the operation list grows, including short strings.
    identity key{plan.table_name(), {}};
    for (std::size_t i = 0; i < count; ++i)
      key.second.push_back(comparable(item.before[plan.key_at(i)]->borrow()));
    operations_.emplace_back(std::move(item));
    try {
      if (!identities_.emplace(std::move(key), operations_.size() - 1).second)
        throw status_error(ORM_STATUS_INVALID_ARGUMENT, "duplicate tracked model key");
    } catch (...) {
      operations_.pop_back();
      throw;
    }
    remaining_ = remaining;
  }

  // Existing command builders validate and copy all parameters on admission.
  template <typename Row, std::enable_if_t<detail::has_model<Row>, int> = 0>
  void insert(const Row &row) {
    check_room();
    auto remaining = remaining_;
    charge(remaining, sizeof(Row));
    auto command = db_.write(row, false, [&](orm_value_t value) { charge_value(remaining, value); });
    operations_.emplace_back(std::move(command));
    remaining_ = remaining;
  }

  // Stage the whole range or none of it. Each command owns its parameters
  // before we advance to the next input, just as for a single insert.
  template <typename Range, std::enable_if_t<detail::insert_range<Range>, int> = 0>
  void insert_many(const Range &rows) {
    check_room(std::size(rows));
    const auto point = checkpoint();
    try {
      for (const auto &row : rows) insert(row);
    } catch (...) {
      rewind(point);
      throw;
    }
  }

  template <typename Row, typename... Keys>
  void remove(Keys &&...keys) {
    check_room();
    const auto parts = detail::checked_key_parts(detail::mapping_for<Row>(), std::forward<Keys>(keys)...);
    auto remaining = remaining_;
    charge(remaining, parts.size() * sizeof(orm_value_t));
    for (const auto &part : parts) charge_value(remaining, part.value);
    operations_.emplace_back(db_.remove_by_key<Row>(parts));
    remaining_ = remaining;
  }

  void discard() noexcept {
    open_ = false;
    identities_.clear();
    operations_.clear();
  }

  // Returning a count means COMMIT succeeded. Consume the unit even on
  // failure so an unknown commit outcome can never replay queued writes.
  std::size_t commit() {
    check_active();
    open_ = false;
    identities_.clear();
    auto operations = std::move(operations_);
    // Even a failed connection check ends the borrow of caller-owned rows.
    check_connection();
    std::size_t count = 0;
    for (auto &op : operations) {
      if (auto *item = std::get_if<tracked>(&op)) {
        item->scan(*item);
        if (item->changes.empty()) continue;
      }
      ++count;
    }
    if (!count) return 0;
    auto tx = db_.begin();
    for (auto &op : operations) {
      if (auto *item = std::get_if<tracked>(&op)) {
        if (!item->changes.empty()) execute(update(*item), tx);
      } else {
        execute(std::move(std::get<model_command>(op)), tx);
      }
    }
    tx.commit();
    return count;
  }

private:
  template <typename Row>
  Row *tracked_row(const identity &key) const {
    const auto it = identities_.find(key);
    if (it == identities_.end()) return nullptr;
    const auto &entry = std::get<tracked>(operations_[it->second]);
    // A physical table and key cannot establish the native C++ object type.
    if (entry.plan != &detail::mapping_for<Row>())
      throw status_error(ORM_STATUS_TYPE_ERROR, "session key belongs to another model");
    return static_cast<Row *>(entry.row);
  }

  struct registration_point { std::size_t size; std::uint64_t remaining; };
  registration_point checkpoint() const noexcept { return {operations_.size(), remaining_}; }
  void rewind(registration_point point) noexcept {
    // Remove index views before releasing their backing snapshot strings.
    for (auto it = identities_.begin(); it != identities_.end();) {
      if (it->second >= point.size) it = identities_.erase(it);
      else ++it;
    }
    while (operations_.size() > point.size) operations_.pop_back();
    remaining_ = point.remaining;
  }

  void check_active() const {
    if (!open_)
      throw status_error(ORM_STATUS_INVALID_STATE, "inactive unit of work");
  }
  void check_connection() const {
    if (!origin_ || db_.native_handle() != origin_)
      throw status_error(ORM_STATUS_INVALID_STATE, "empty or moved connection");
    orm_error_t error;
    orm_error_init(&error);
    detail::check_status(orm_connection_check(origin_, &error), error);
  }
  void check_open() const {
    check_active();
    check_connection();
  }
  void check_room(std::uint64_t count = 1) const {
    check_open();
    if (count > db_.limits_.rows - operations_.size())
      throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "too many unit of work operations");
  }
  static void charge(std::uint64_t &remaining, std::size_t bytes) {
    if (bytes > remaining)
      throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "unit of work snapshot exceeds byte limit");
    remaining -= bytes;
  }
  static scalar comparable(orm_value_t value) {
    switch (value.kind) {
      case ORM_VALUE_NULL: return std::monostate{};
      case ORM_VALUE_INT64: return value.data.int64_value;
      case ORM_VALUE_UINT64: return value.data.uint64_value;
      case ORM_VALUE_DOUBLE:
        if (!std::isfinite(value.data.double_value))
          throw status_error(ORM_STATUS_OUT_OF_RANGE, "non-finite tracked value");
        return value.data.double_value;
      case ORM_VALUE_BOOLEAN:
        if (value.data.boolean_value > 1u)
          throw status_error(ORM_STATUS_INVALID_ARGUMENT, "invalid boolean value");
        return value.data.boolean_value != 0;
      case ORM_VALUE_TEXT:
      case ORM_VALUE_BLOB: return detail::buffer_bytes(value);
      default: throw status_error(ORM_STATUS_TYPE_ERROR, "unsupported tracked value");
    }
  }
  static void charge_value(std::uint64_t &remaining, orm_value_t value) {
    const auto part = comparable(value);
    if (const auto *bytes = std::get_if<std::string_view>(&part)) charge(remaining, bytes->size());
  }
  template <typename Row>
  static void scan(tracked &item) {
    const auto &row = *static_cast<const Row *>(item.row);
    detail::validate_row(row);
    for (std::size_t i = 0; i < item.plan->size(); ++i) {
      const auto &before = item.before[i];
      const auto now = item.plan->field_value(i, row);
      if (before.has_value() != now.has_value())
        throw status_error(ORM_STATUS_INVALID_ARGUMENT, "cannot compare an absent tracked field");
      if (!now || comparable(before->borrow()) == comparable(*now)) continue;
      if (item.plan->role(i) != column_role::writable)
        throw status_error(ORM_STATUS_INVALID_ARGUMENT, "changed immutable tracked field");
      item.changes.emplace_back(i, *now);
    }
  }
  model_command update(const tracked &item) {
    const auto &plan = *item.plan;
    auto command = db_.update(item.plan->table_name());
    detail::bind_key(command, plan, [&](std::size_t, std::size_t field) {
      return item.before[field]->borrow();
    });
    for (const auto &[i, value] : item.changes) {
      command.set(plan.name(i), value);
      command.where(plan.name(i), ORM_COMPARE_EQUAL, item.before[i]->borrow());
    }
    return model_command(std::move(command));
  }
  static void execute(model_command command, transaction &tx) {
    if (std::move(command).affected(tx) != 1)
      throw status_error(ORM_STATUS_CONSTRAINT, "expected exactly one affected row in unit of work");
  }

  connection &db_;
  orm_connection_t *origin_;
  std::uint64_t remaining_;
  bool open_ = true;
  std::vector<operation> operations_;
  // Indices stay valid when operations_ grows. The key borrows the immutable
  // before-image, never buffers from the user's editable row.
  std::map<identity, std::size_t> identities_;
};

} // namespace orm
#endif
