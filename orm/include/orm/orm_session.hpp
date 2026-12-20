#ifndef ORM_SESSION_HPP
#define ORM_SESSION_HPP

#include "orm_association.hpp"
#include "orm_unit_of_work.hpp"

#include <algorithm>
#include <iterator>
#include <set>

namespace orm {

// One synchronous editing scope. Rows have stable addresses until destruction,
// including after commit or discard. The connection must outlive this object.
class session final {
  using identity = unit_of_work::identity;
  using owner = std::unique_ptr<void, void (*)(void *)>;
public:
  explicit session(connection &db) : work_(db) {}
  session(const session &) = delete;
  session &operator=(const session &) = delete;

  [[nodiscard]] std::size_t size() const noexcept { return rows_.size(); }

  template <typename Row, typename... Keys>
  [[nodiscard]] Row *find(Keys &&...keys) & {
    work_.check_open();
    const auto &plan = detail::mapping_for<Row>();
    const auto parts = detail::checked_key_parts(plan, std::forward<Keys>(keys)...);
    identity key{plan.table_name(), {}};
    for (const auto &part : parts) key.second.push_back(unit_of_work::comparable(part.value));
    if (auto *hit = lookup<Row>(key)) return hit;

    auto input = work_.db_.select<Row>();
    input.query_.where_key(parts.data(), static_cast<std::uint32_t>(parts.size()));
    auto records = read(std::move(input), &key);
    return records.empty() ? nullptr : records.front();
  }

  template <typename Row>
  [[nodiscard]] std::vector<Row *> load(selection<Row> &&input) & {
    work_.check_open();
    if (input.origin_ != work_.origin_)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "selection belongs to another connection");
    detail::mapping_for<Row>().key_count();
    return read(std::move(input), nullptr);
  }

  template <typename Child, typename Range>
  [[nodiscard]] auto has_many(const Range &parents, association_options options = {}) & {
    return related<Child, true>(parents, options);
  }
  template <typename Child, typename Range, std::size_t N>
  [[nodiscard]] auto has_many(const Range &parents,
                              const detail::association_members<Child, N> &options) & {
    return related<Child, true>(parents, options);
  }
  template <typename Parent, typename Range>
  [[nodiscard]] auto belongs_to(const Range &children, association_options options = {}) & {
    return related<Parent, false>(children, options);
  }
  template <typename Parent, typename Range, typename Child, std::size_t N>
  [[nodiscard]] auto belongs_to(const Range &children,
                                const detail::association_members<Child, N> &options) & {
    return related<Parent, false>(children, options);
  }

  template <typename Row> void insert(const Row &row) { work_.insert(row); }
  template <typename Range, std::enable_if_t<detail::insert_range<Range>, int> = 0>
  void insert_many(const Range &rows) { work_.insert_many(rows); }
  template <typename Row, typename... Keys> void remove(Keys &&...keys) {
    work_.remove<Row>(std::forward<Keys>(keys)...);
  }
  std::size_t commit() { return work_.commit(); }
  void discard() noexcept { work_.discard(); }

private:
  template <typename Row> static identity key_of(const Row &row) {
    const auto &plan = detail::mapping_for<Row>();
    identity key{plan.table_name(), {}};
    const auto count = plan.key_count();
    for (std::size_t i = 0; i < count; ++i) {
      const auto field = plan.key_at(i);
      key.second.push_back(unit_of_work::comparable(plan.field_value(field, row).value()));
    }
    return key;
  }

  template <typename Row> Row *lookup(const identity &key) const {
    auto *row = work_.tracked_row<Row>(key);
    if (row && key_of(*row) != key)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "changed session key");
    return row;
  }

  template <typename Row>
  Row *parent(const std::vector<detail::association_column> &columns,
              const detail::association_key &parts) const {
    const auto &plan = detail::mapping_for<Row>();
    if (columns.size() != plan.key_count()) return nullptr;
    identity key{plan.table_name(), {}};
    for (std::size_t i = 0; i < columns.size(); ++i) {
      const auto field = plan.key_at(i);
      const auto column = std::find_if(columns.begin(), columns.end(),
          [&](const auto &pair) { return pair.target == field; });
      if (column == columns.end()) return nullptr; // alternate unique key
      const auto value = detail::association_value(parts[column - columns.begin()], column->kind);
      key.second.push_back(unit_of_work::comparable(plan.checked_value(field, value)));
    }
    return lookup<Row>(key);
  }

  // Publish a whole read or undo only its newly registered rows. Remove
  // borrowed index views before releasing snapshot strings and native rows.
  template <typename F> auto admit(F action) {
    const auto start = work_.checkpoint();
    const auto count = rows_.size();
    try {
      return action();
    } catch (...) {
      work_.rewind(start);
      while (rows_.size() > count) rows_.pop_back();
      throw;
    }
  }

  template <typename Row> Row *retain(std::unique_ptr<detail::owned_row<Row>> &incoming) {
    auto &row = incoming->value;
    if (auto *hit = lookup<Row>(key_of(row))) return hit;
    // The edited native record and the immutable snapshot share one budget.
    detail::charge_row(row, work_.remaining_);
    work_.track(row);
    owner record(incoming.release(), [](void *p) { delete static_cast<detail::owned_row<Row> *>(p); });
    rows_.push_back(std::move(record));
    return std::addressof(row);
  }

  template <typename Row>
  std::vector<Row *> read(selection<Row> input, const identity *requested) {
    const auto &limits = work_.db_.limits_;
    auto remaining = limits.bytes;
    std::vector<std::unique_ptr<detail::owned_row<Row>>> incoming;
    detail::consume_rows(std::move(input), nullptr, limits.rows, remaining, incoming,
        [&](const Row &row) {
          if (requested && (incoming.size() > 1 || key_of(row) != *requested))
            throw status_error(ORM_STATUS_CONSTRAINT, "expected one exact model key");
        });
    return admit([&] {
      std::vector<Row *> result;
      result.reserve(incoming.size());
      std::set<Row *> seen;
      for (auto &item : incoming) {
        auto *row = retain(item);
        if (!seen.insert(row).second)
          throw status_error(ORM_STATUS_CONSTRAINT, "nonunique model key in selection");
        result.push_back(row);
      }
      return result;
    });
  }

  template <typename Target, bool Many, typename Range, typename Selector>
  association_view<Target, Many> related(const Range &input, const Selector &options) {
    using Element = std::remove_cv_t<std::remove_reference_t<decltype(*std::data(input))>>;
    if constexpr (std::is_pointer_v<Element>) {
      return related_rows<Target, Many>(std::data(input), std::size(input), options);
    } else {
      static_assert(std::is_pointer_v<Element>,
          "Session associations expect pointers from this session's load() or find(). "
          "For a range of row values use orm::has_many or orm::belongs_to.");
    }
  }

  template <typename Target, bool Many, typename Row, typename Selector>
  association_view<Target, Many> related_rows(Row *const *pointers, std::size_t size,
                                              const Selector &options) {
    work_.check_open();
    detail::mapping_for<Target>().key_count();
    using Source = std::remove_cv_t<Row>;
    if (!pointers && size)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "missing session association input");
    auto batch = detail::association_loader::load_range<Target, Many, Source>(
        work_.db_, nullptr, size, options, [&](std::size_t i) -> const Source & {
          const auto *row = pointers[i];
          if (!row || lookup<Source>(key_of(*row)) != row)
            throw status_error(ORM_STATUS_INVALID_ARGUMENT, "expected a row owned by this session");
          return *row;
        }, [&](const auto &columns, const auto &key) {
          return parent<Target>(columns, key);
        });
    return admit([&] {
      association_view<Target, Many> result;
      result.positions_ = std::move(batch.positions_);
      result.queries_ = batch.query_count();
      result.count_ = batch.row_count();
      result.groups_.resize(batch.groups_.size());
      std::set<Target *> seen;
      for (auto &item : batch.rows_)
        if (!seen.insert(retain(item)).second)
          throw status_error(ORM_STATUS_CONSTRAINT, "nonunique associated model key");
      for (std::size_t i = 0; i < batch.groups_.size(); ++i) {
        for (const auto *loaded : batch.groups_[i]) {
          auto *row = lookup<Target>(key_of(*loaded));
          if (!row) throw status_error(ORM_STATUS_INVALID_STATE, "missing associated session row");
          result.groups_[i].push_back(row);
        }
      }
      return result;
    });
  }

  std::vector<owner> rows_;
  unit_of_work work_; // Destroy borrowed snapshots before the owned records.
};

} // namespace orm
#endif
