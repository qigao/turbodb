#ifndef ORM_ASSOCIATION_HPP
#define ORM_ASSOCIATION_HPP

#include "orm_schema.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <variant>

namespace orm {

class session;

struct association_options {
  std::string_view foreign_key{};
  std::size_t batch_size;

  template <typename Name = std::string_view, typename = detail::text_input<Name>>
  constexpr association_options(const Name &name = {}, std::size_t batch = ORM_C_DEFAULT_MAX_PREDICATES)
      : foreign_key(detail::text_view(name)), batch_size(batch) {}
};

namespace detail {
// Names borrow the immutable model mapping. Keep the child type until the
// loader knows both sides and can match the entire ordered foreign key.
template <typename Child, std::size_t N> struct association_members {
  const std::array<std::string_view, N> columns;
  std::size_t batch_size = association_options{}.batch_size;
};

template <typename Child>
bool matches_key(const sqlite_foreign_key &key, const association_options &options) {
  return options.foreign_key.empty() || options.foreign_key == key.constraint;
}
template <typename Child, typename Selected, std::size_t N>
bool matches_key(const sqlite_foreign_key &key, const association_members<Selected, N> &options) {
  static_assert(std::is_same_v<Child, Selected>, "via() requires members of the child model");
  if (key.columns.size() != N) return false;
  for (std::size_t i = 0; i < N; ++i)
    if (key.columns[i].first != options.columns[i]) return false;
  return true;
}

// A selection load owns its source rows. For caller-supplied ranges there
// is no retained source and no source() accessor.
template <typename Row> class association_sources {
public:
  [[nodiscard]] const Row &source(std::size_t i) const & { return sources_.at(i)->value; }
  const Row &source(std::size_t) const && = delete;
private:
  friend struct association_loader;
  std::vector<std::unique_ptr<owned_row<Row>>> sources_;
};
template <> class association_sources<void> {};
} // namespace detail

// Duplicate positions share one group. Session views own the grouping and
// borrow their entities. Standalone loads additionally own the rows below.
template <typename Row, bool Many>
class association_view {
public:
  association_view(const association_view &) = delete;
  association_view &operator=(const association_view &) = delete;
  association_view(association_view &&) noexcept = default;
  association_view &operator=(association_view &&) noexcept = default;
  [[nodiscard]] std::size_t size() const noexcept { return positions_.size(); }
  [[nodiscard]] std::size_t row_count() const noexcept { return count_; }
  [[nodiscard]] std::size_t query_count() const noexcept { return queries_; }
  [[nodiscard]] decltype(auto) operator[](std::size_t i) const & {
    const auto &group = groups_.at(positions_.at(i));
    if constexpr (Many) return (group);
    else return group.empty() ? nullptr : group.front();
  }
  void operator[](std::size_t) const && = delete;
private:
  friend struct detail::association_loader;
  friend class session;
  template <typename, bool, typename> friend class associations;
  association_view() = default;
  std::vector<std::vector<Row *>> groups_{1}; // group zero represents SQL NULL
  std::vector<std::size_t> positions_;
  std::size_t queries_ = 0;
  std::size_t count_ = 0;
};

template <typename Row, bool Many, typename Source = void>
class associations final : public detail::association_sources<Source>,
                           private association_view<const Row, Many> {
  using view_type = association_view<const Row, Many>;
public:
  using view_type::size;
  using view_type::row_count;
  using view_type::query_count;
  using view_type::operator[];
  associations(const associations &) = delete;
  associations &operator=(const associations &) = delete;
  associations(associations &&) noexcept = default;
  associations &operator=(associations &&) noexcept = default;
private:
  friend struct detail::association_loader;
  friend class session;
  associations() = default;
  std::vector<std::unique_ptr<detail::owned_row<Row>>> rows_;
};

namespace detail {
struct association_column {
  std::size_t source;
  std::size_t target;
  orm_value_kind_t kind;
};

inline std::size_t physical_index(const model_plan &plan, std::string_view column) {
  for (std::size_t i = 0; i < plan.size(); ++i)
    if (column == plan.name(i)) return i;
  throw status_error(ORM_STATUS_TYPE_ERROR, "foreign key column missing from model");
}

template <typename Row>
orm_value_kind_t association_kind(std::size_t index) {
  switch (row_structure<Row>().fields[index].value->kind) {
    case CMETA_DATA_SINT:
    case CMETA_DATA_UINT: return ORM_VALUE_INT64;
    case CMETA_DATA_STRING: return ORM_VALUE_TEXT;
    case CMETA_DATA_BYTES: return ORM_VALUE_BLOB;
    default: throw status_error(ORM_STATUS_UNSUPPORTED, "unsupported SQLite association key type");
  }
}

template <typename Child>
const std::vector<sqlite_foreign_key> &association_keys() {
  if constexpr (has_sqlite_schema<Child>) {
    static const auto keys = sqlite_schema<Child>::foreign_keys();
    return keys;
  } else {
    static_assert(has_sqlite_schema<Child>,
        "Include the generated SQLite .orm.hpp for the child table with db_foreign_key.");
  }
}

template <typename Source, typename Target, bool Many, typename Selector>
std::vector<association_column> association_columns(const Selector &options) {
  using Child = std::conditional_t<Many, Target, Source>;
  const auto &source = mapping_for<Source>();
  const auto &target = mapping_for<Target>();
  const auto &parent = Many ? source : target;
  const sqlite_foreign_key *match = nullptr;
  for (const auto &key : association_keys<Child>()) {
    if (key.target != parent.table_name() || !matches_key<Child>(key, options)) continue;
    if (match) throw status_error(ORM_STATUS_INVALID_ARGUMENT, "ambiguous association, name the foreign key");
    match = &key;
  }
  if (!match) throw status_error(ORM_STATUS_INVALID_ARGUMENT, "no matching foreign key");
  if (match->columns.empty() || match->columns.size() > model_plan::capacity)
    throw status_error(ORM_STATUS_TYPE_ERROR, "invalid foreign key arity");
  std::vector<association_column> columns;
  for (const auto &pair : match->columns) {
    const auto from = physical_index(source, Many ? pair.second : pair.first);
    const auto to = physical_index(target, Many ? pair.first : pair.second);
    const auto kind = association_kind<Source>(from);
    if (kind != association_kind<Target>(to))
      throw status_error(ORM_STATUS_TYPE_ERROR, "incompatible association columns");
    columns.push_back({from, to, kind});
  }
  return columns;
}

// The index borrows the input only during this synchronous call. A tuple
// preserves component boundaries, embedded zeros and SQLite binary equality.
using association_key = std::vector<std::variant<std::int64_t, std::string_view>>;
struct association_slot { std::size_t position; std::uint64_t bytes; };
using association_index = std::map<association_key, association_slot>;

template <typename Row>
association_key read_association_key(const Row &row, const std::vector<association_column> &columns,
                                     bool source) {
  if constexpr (message_traits<Row>::enabled) {
    // A NULL component suppresses the lookup only for a fully supplied tuple.
    bool has_null = false;
    for (const auto &column : columns) {
      const auto state = row_field_state(row, source ? column.source : column.target);
      if (state == field_state::absent)
        throw status_error(ORM_STATUS_INVALID_ARGUMENT, "association key is absent");
      if (state == field_state::null) has_null = true;
    }
    if (has_null) return {};
  }
  association_key result;
  result.reserve(columns.size());
  for (const auto &column : columns) {
    const auto i = source ? column.source : column.target;
    const auto value = mapping_for<Row>().read(i, &row);
    if (value.kind == ORM_VALUE_INT64) result.emplace_back(value.data.int64_value);
    else if (value.kind == ORM_VALUE_UINT64) {
      if (value.data.uint64_value > static_cast<std::uint64_t>(INT64_MAX))
        throw status_error(ORM_STATUS_OUT_OF_RANGE, "association key exceeds SQLite integer range");
      result.emplace_back(static_cast<std::int64_t>(value.data.uint64_value));
    } else if (value.kind == ORM_VALUE_TEXT || value.kind == ORM_VALUE_BLOB) {
      result.emplace_back(buffer_bytes(value));
    } else throw status_error(ORM_STATUS_TYPE_ERROR, "invalid association key representation");
  }
  return result;
}

inline std::uint64_t association_key_bytes(const association_key &key, std::uint64_t limit) {
  std::uint64_t bytes = 0;
  for (const auto &part : key) {
    if (const auto *s = std::get_if<std::string_view>(&part)) {
      if (s->size() > limit - bytes)
        throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "association key exceeds parameter byte limit");
      bytes += s->size();
    }
  }
  return bytes;
}

inline orm_value_t association_value(const association_key::value_type &part, orm_value_kind_t kind) {
  if (const auto *number = std::get_if<std::int64_t>(&part)) return orm_i64(*number);
  const auto bytes = std::get<std::string_view>(part);
  return kind == ORM_VALUE_TEXT ? orm_text_v(view(bytes)) : orm_blob(bytes.data(), bytes.size());
}

// A single balanced OR group contains complete AND tuples. This uses the
// existing parameter and driver contracts for both simple and composite keys.
inline void bind_associations(orm_query_t *query, const model_plan &target,
    const std::vector<association_column> &columns, association_index::const_iterator first,
    association_index::const_iterator last) {
  std::vector<orm_condition_t> terms;
  if (first == last) throw status_error(ORM_STATUS_INVALID_STATE, "empty association key batch");
  const bool multiple = std::next(first) != last;
  for (auto key = first; key != last; ++key) {
    const auto begin = terms.size();
    for (std::size_t i = 0; i < columns.size(); ++i) {
      const auto &column = columns[i];
      terms.push_back({view(target.name(column.target)), ORM_COMPARE_EQUAL,
                       association_value(key->first[i], column.kind), {}});
    }
    if (begin) terms[begin].group.join_or = 1;
    if (multiple && columns.size() > 1) {
      ++terms[begin].group.opens;
      ++terms.back().group.closes;
    }
  }
  if (multiple) {
    ++terms.front().group.opens;
    ++terms.back().group.closes;
  }
  orm_error_t error;
  orm_error_init(&error);
  check_status(orm_query_where_group(query, terms.data(), static_cast<std::uint32_t>(terms.size()),
                                    &error), error);
}

template <typename Row>
void charge_row(const Row &row, std::uint64_t &remaining) {
  const auto charge = [&](std::size_t bytes) {
    if (bytes > remaining)
      throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "retained rows exceed byte limit");
    remaining -= bytes;
  };
  charge(sizeof(Row));
  const auto &plan = mapping_for<Row>();
  const auto &shape = row_structure<Row>();
  for (std::size_t i = 0; i < plan.size(); ++i) {
    const auto kind = shape.fields[i].value->kind;
    if (kind != CMETA_DATA_STRING && kind != CMETA_DATA_BYTES) continue;
    const auto value = plan.field_value(i, row);
    if (!value || value->kind == ORM_VALUE_NULL) continue;
    charge(buffer_bytes(*value).size());
  }
}

template <typename Row, typename Accept>
void consume_rows(selection<Row> select, transaction *tx, std::uint64_t max_rows,
                  std::uint64_t &remaining,
                  std::vector<std::unique_ptr<owned_row<Row>>> &storage, Accept accept) {
  auto stream = tx ? std::move(select).open(*tx) : std::move(select).open();
  for (;;) {
    auto owned = std::make_unique<owned_row<Row>>();
    const auto step = owned->receive(stream);
    if (step == CFLOW_STEP_DONE) break;
    if (storage.size() >= max_rows)
      throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "too many retained rows");
    charge_row(owned->value, remaining);
    storage.push_back(std::move(owned));
    accept(storage.back()->value);
    if (step == CFLOW_STEP_VALUE_AND_DONE) break;
  }
}

struct association_loader {
  static void check_input(connection &db, transaction *tx, std::size_t batch_size) {
    if (!db.handle_ || (tx && !tx->native_handle()))
      throw status_error(ORM_STATUS_INVALID_STATE, "empty association connection or transaction");
    if (!batch_size)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "empty association batch");
    // An empty input or a NULL key can finish without opening a cursor.
    orm_error_t error;
    orm_error_init(&error);
    const auto status = tx ? orm_transaction_check(tx->native_handle(), db.handle_, &error)
                           : orm_connection_check(db.handle_, &error);
    check_status(status, error);
  }

  template <typename Target, bool Many, typename Range, typename Selector>
  static auto load(connection &db, transaction *tx, const Range &input, const Selector &options) {
    using Source = std::remove_cv_t<std::remove_reference_t<decltype(*std::data(input))>>;
    const auto size = std::size(input);
    const auto *rows = std::data(input);
    if (size && !rows) throw status_error(ORM_STATUS_INVALID_ARGUMENT, "missing association input");
    return load_range<Target, Many, Source>(db, tx, size, options,
        [&](std::size_t i) -> const Source & { return rows[i]; });
  }

  template <typename Target, bool Many, typename Source, typename Selector, typename Read,
            typename Lookup = std::nullptr_t>
  static auto load_range(connection &db, transaction *tx, std::size_t size,
                         const Selector &options, Read read, Lookup lookup = nullptr) {
    check_input(db, tx, options.batch_size);
    if (size > db.limits_.rows)
      throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "too many association inputs");
    const auto columns = association_columns<Source, Target, Many>(options);
    associations<Target, Many> result;
    auto remaining = db.limits_.bytes;
    fetch(db, tx, options.batch_size, columns, result, remaining, [&](auto add) {
      for (std::size_t i = 0; i < size; ++i) add(read(i));
    }, lookup);
    return result;
  }

  template <typename Target, bool Many, typename Source, typename Selector>
  static auto load(connection &db, transaction *tx, selection<Source> &&input,
                   const Selector &options) {
    check_input(db, tx, options.batch_size);
    if (input.origin_ != db.handle_)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "association selection belongs to another connection");
    const auto columns = association_columns<Source, Target, Many>(options);
    associations<Target, Many, Source> result;
    result.queries_ = 1;
    auto remaining = db.limits_.bytes;
    fetch(db, tx, options.batch_size, columns, result, remaining, [&](auto add) {
      consume_rows(std::move(input), tx, db.limits_.rows, remaining, result.sources_, add);
    });
    return result;
  }

private:
  template <bool Many, typename Lookup>
  static constexpr bool use_cache = !Many && !std::is_same_v<Lookup, std::nullptr_t>;

  template <typename Target, bool Many, typename Source, typename Collect, typename Lookup = std::nullptr_t>
  static void fetch(connection &db, transaction *tx, std::size_t batch_size,
                    const std::vector<association_column> &columns,
                    associations<Target, Many, Source> &result, std::uint64_t &remaining,
                    Collect collect, Lookup lookup = nullptr) {
    const auto &limits = db.limits_;
    const auto capacity = std::min(batch_size,
        std::min(limits.parameters, limits.predicates) / columns.size());
    association_index keys;
    collect([&](const auto &row) {
      auto key = read_association_key(row, columns, true);
      if (key.empty()) {
        result.positions_.push_back(0);
        return;
      }
      const auto [it, added] = keys.try_emplace(std::move(key), association_slot{result.groups_.size(), 0});
      result.positions_.push_back(it->second.position);
      if (!added) return;
      result.groups_.emplace_back();
      if constexpr (use_cache<Many, Lookup>) {
        if (auto *hit = lookup(columns, it->first)) {
          result.groups_.back().push_back(hit);
          ++result.count_;
          return;
        }
      }
      if (!capacity) throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "foreign key exceeds batch capacity");
      it->second.bytes = association_key_bytes(it->first, limits.parameter_bytes);
    });

    // Keep hits in the index until all duplicate positions have been assigned.
    if constexpr (use_cache<Many, Lookup>) {
      for (auto it = keys.begin(); it != keys.end();) {
        if (!result.groups_[it->second.position].empty()) it = keys.erase(it);
        else ++it;
      }
    }

    for (auto first = keys.cbegin(); first != keys.cend();) {
      auto last = first;
      auto bytes = limits.parameter_bytes;
      for (std::size_t n = 0; n < capacity && last != keys.cend(); ++n) {
        const auto cost = last->second.bytes;
        if (cost > bytes) break;
        bytes -= cost;
        ++last;
      }
      auto select = db.select<Target>();
      bind_associations(select.query_.native_handle(), mapping_for<Target>(), columns, first, last);
      ++result.queries_;
      consume_rows(std::move(select), tx, limits.rows, remaining, result.rows_, [&](const Target &row) {
        const auto key = read_association_key(row, columns, false);
        const auto found = keys.find(key);
        if (found == keys.end() || key < first->first || (last != keys.end() && !(key < last->first)))
          throw status_error(ORM_STATUS_CONSTRAINT, "unexpected association key in query result");
        auto &group = result.groups_[found->second.position];
        if (!Many && !group.empty())
          throw status_error(ORM_STATUS_CONSTRAINT, "foreign key references multiple parents");
        group.push_back(&row);
      });
      if constexpr (!Many) {
        for (auto i = first; i != last; ++i)
          if (result.groups_[i->second.position].empty())
            throw status_error(ORM_STATUS_CONSTRAINT, "foreign key references a missing parent");
      }
      first = last;
    }
    result.count_ += result.rows_.size();
  }
};
} // namespace detail

template <typename Child, typename... Members,
          std::enable_if_t<(sizeof...(Members) > 0) && (std::is_object_v<Members> && ...), int> = 0>
[[nodiscard]] auto via(Members Child::*...members) {
  static_assert(sizeof...(Members) <= detail::model_plan::capacity, "too many foreign key members");
  const auto &plan = detail::mapping_for<Child>();
  return detail::association_members<Child, sizeof...(Members)>{{plan.name(plan.find(members))...}};
}

template <typename Parent, typename Range>
[[nodiscard]] auto belongs_to(connection &db, Range &&children, association_options options = {}) {
  return detail::association_loader::load<Parent, false>(db, nullptr, std::forward<Range>(children), options);
}
template <typename Parent, typename Range, typename Child, std::size_t N>
[[nodiscard]] auto belongs_to(connection &db, Range &&children,
                              const detail::association_members<Child, N> &options) {
  return detail::association_loader::load<Parent, false>(db, nullptr, std::forward<Range>(children), options);
}
template <typename Parent, typename Range>
[[nodiscard]] auto belongs_to(connection &db, transaction &tx, Range &&children,
                              association_options options = {}) {
  return detail::association_loader::load<Parent, false>(db, &tx, std::forward<Range>(children), options);
}
template <typename Parent, typename Range, typename Child, std::size_t N>
[[nodiscard]] auto belongs_to(connection &db, transaction &tx, Range &&children,
                              const detail::association_members<Child, N> &options) {
  return detail::association_loader::load<Parent, false>(db, &tx, std::forward<Range>(children), options);
}
template <typename Child, typename Range>
[[nodiscard]] auto has_many(connection &db, Range &&parents, association_options options = {}) {
  return detail::association_loader::load<Child, true>(db, nullptr, std::forward<Range>(parents), options);
}
template <typename Child, typename Range, std::size_t N>
[[nodiscard]] auto has_many(connection &db, Range &&parents,
                            const detail::association_members<Child, N> &options) {
  return detail::association_loader::load<Child, true>(db, nullptr, std::forward<Range>(parents), options);
}
template <typename Child, typename Range>
[[nodiscard]] auto has_many(connection &db, transaction &tx, Range &&parents,
                            association_options options = {}) {
  return detail::association_loader::load<Child, true>(db, &tx, std::forward<Range>(parents), options);
}
template <typename Child, typename Range, std::size_t N>
[[nodiscard]] auto has_many(connection &db, transaction &tx, Range &&parents,
                            const detail::association_members<Child, N> &options) {
  return detail::association_loader::load<Child, true>(db, &tx, std::forward<Range>(parents), options);
}
} // namespace orm

#endif
