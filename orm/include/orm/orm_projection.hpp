#ifndef ORM_PROJECTION_HPP
#define ORM_PROJECTION_HPP

#include "orm.hpp"
#include <cmath>
#include <limits>

namespace orm {
namespace detail {
template <typename A, typename B>
inline constexpr bool compatible_columns =
    std::is_same_v<A, B> || (text_field<A> && text_field<B>);

template <typename Pointer, typename Target, typename B, orm_aggregate_t Function>
struct projection_member {
  using target_type = Target;
  static constexpr auto function = Function;
  Pointer source;
  B Target::*target;
};

template <typename Pointer, orm_aggregate_t Function>
struct aggregate_condition {
  Pointer source;
  orm_compare_t comparison;
  orm_value_t value;
};

template <typename Pointer, orm_aggregate_t Function>
struct aggregate_expression {
  using result_type = std::conditional_t<
      Function == ORM_AGG_SUM_DOUBLE || Function == ORM_AGG_AVG ||
      Function == ORM_AGG_MIN_DOUBLE || Function == ORM_AGG_MAX_DOUBLE,
      double, std::int64_t>;
  Pointer source;

  template <typename T> auto operator==(T v) const { return compare(ORM_COMPARE_EQUAL, v); }
  template <typename T> auto operator!=(T v) const { return compare(ORM_COMPARE_NOT_EQUAL, v); }
  template <typename T> auto operator<(T v) const { return compare(ORM_COMPARE_LESS, v); }
  template <typename T> auto operator<=(T v) const { return compare(ORM_COMPARE_LESS_EQUAL, v); }
  template <typename T> auto operator>(T v) const { return compare(ORM_COMPARE_GREATER, v); }
  template <typename T> auto operator>=(T v) const { return compare(ORM_COMPARE_GREATER_EQUAL, v); }
private:
  template <typename T>
  auto compare(orm_compare_t op, T input) const {
    static_assert(field_input<result_type, T>, "incompatible aggregate comparison");
    if constexpr (std::is_integral_v<T>) {
      if constexpr (std::is_unsigned_v<T>) {
        if (input > static_cast<std::uint64_t>(INT64_MAX))
          throw status_error(ORM_STATUS_OUT_OF_RANGE, "HAVING integer out of range");
      }
      return aggregate_condition<Pointer, Function>{source, op, orm_i64(static_cast<std::int64_t>(input))};
    } else {
      if (!std::isfinite(input) || input > std::numeric_limits<double>::max() ||
          input < std::numeric_limits<double>::lowest())
        throw status_error(ORM_STATUS_OUT_OF_RANGE, "HAVING value out of range");
      return aggregate_condition<Pointer, Function>{source, op, orm_f64(static_cast<double>(input))};
    }
  }
};

// Materialize the single scalar returned by SQL. No user row mapping or
// per-translation-unit CMeta binding is needed for this internal column.
inline std::int64_t count_rows(query input, transaction *tx) {
  const orm_projection_t column{{}, view("n")};
  const orm_aggregate_t fn = ORM_AGG_COUNT_ALL;
  orm_error_t error;
  orm_error_init(&error);
  check_status(orm_query_project_aggregates(input.native_handle(), &column, &fn, 1, &error), error);
  orm_result_t *raw = nullptr;
  const auto status = tx
      ? orm_query_execute_in_transaction(input.native_handle(), tx->native_handle(), &raw, &error)
      : orm_query_execute(input.native_handle(), &raw, &error);
  check_status(status, error);
  std::unique_ptr<orm_result_t, decltype(&orm_result_destroy)> result(raw, orm_result_destroy);
  std::uint64_t rows, columns;
  check_status(orm_result_row_count(raw, &rows, &error), error);
  check_status(orm_result_column_count(raw, &columns, &error), error);
  if (rows != 1 || columns != 1)
    throw status_error(ORM_STATUS_CONSTRAINT, "COUNT(*) requires a single scalar");
  orm_value_kind_t kind;
  check_status(orm_result_value_kind(raw, 0, 0, &kind, &error), error);
  if (kind == ORM_VALUE_UINT64) {
    std::uint64_t n;
    check_status(orm_result_get_uint64(raw, 0, 0, &n, &error), error);
    if (n > INT64_MAX) throw status_error(ORM_STATUS_OUT_OF_RANGE, "COUNT(*) exceeds int64");
    return static_cast<std::int64_t>(n);
  }
  std::int64_t n;
  check_status(orm_result_get_int64(raw, 0, 0, &n, &error), error);
  if (n < 0) throw status_error(ORM_STATUS_OUT_OF_RANGE, "negative COUNT(*)");
  return n;
}
} // namespace detail

constexpr auto count() noexcept {
  return detail::aggregate_expression<std::nullptr_t, ORM_AGG_COUNT_ALL>{nullptr};
}
template <typename Row, typename Member>
constexpr auto count(Member Row::*member) noexcept {
  return detail::aggregate_expression<Member Row::*, ORM_AGG_COUNT>{member};
}
template <typename Row, typename Member, std::enable_if_t<std::is_object_v<Member>, int> = 0>
constexpr auto count_distinct(Member Row::*member) noexcept {
  return detail::aggregate_expression<Member Row::*, ORM_AGG_COUNT_DISTINCT>{member};
}
template <typename Row, typename Member, detail::numeric_member<Member> = 0>
constexpr auto min(Member Row::*member) noexcept {
  constexpr auto fn = std::is_floating_point_v<Member> ? ORM_AGG_MIN_DOUBLE : ORM_AGG_MIN_INT64;
  return detail::aggregate_expression<Member Row::*, fn>{member};
}
template <typename Row, typename Member, detail::numeric_member<Member> = 0>
constexpr auto max(Member Row::*member) noexcept {
  constexpr auto fn = std::is_floating_point_v<Member> ? ORM_AGG_MAX_DOUBLE : ORM_AGG_MAX_INT64;
  return detail::aggregate_expression<Member Row::*, fn>{member};
}
template <typename Row, typename Member, detail::numeric_member<Member> = 0>
constexpr auto sum(Member Row::*member) noexcept {
  constexpr auto fn = std::is_floating_point_v<Member> ? ORM_AGG_SUM_DOUBLE : ORM_AGG_SUM_INT64;
  return detail::aggregate_expression<Member Row::*, fn>{member};
}
template <typename Row, typename Member, detail::numeric_member<Member> = 0>
constexpr auto avg(Member Row::*member) noexcept {
  return detail::aggregate_expression<Member Row::*, ORM_AGG_AVG>{member};
}

template <typename Source, typename A, typename Target, typename B,
          std::enable_if_t<detail::compatible_columns<A, B>, int> = 0>
constexpr auto as(A Source::*source, B Target::*target) noexcept {
  return detail::projection_member<A Source::*, Target, B, ORM_AGG_NONE>{source, target};
}

template <typename Pointer, orm_aggregate_t Function, typename Target, typename B,
          std::enable_if_t<std::is_same_v<B, typename detail::aggregate_expression<
              Pointer, Function>::result_type>, int> = 0>
constexpr auto as(detail::aggregate_expression<Pointer, Function> expr, B Target::*target) noexcept {
  return detail::projection_member<Pointer, Target, B, Function>{expr.source, target};
}

// Projection ends the builder. The publisher always decodes the canonical
// DTO names, even when the same type also has a physical table mapping.
template <typename Row> class projected_selection final {
public:
  [[nodiscard]] row_result<Row> first() && { return std::move(query_).template first<Row>(); }
  [[nodiscard]] row_result<Row> first(transaction &tx) && {
    return std::move(query_).template first<Row>(tx);
  }
  [[nodiscard]] row_result<Row> one() && { return std::move(query_).template one<Row>(); }
  [[nodiscard]] row_result<Row> one(transaction &tx) && {
    return std::move(query_).template one<Row>(tx);
  }
  [[nodiscard]] bool exists() && { return std::move(query_).template exists<Row>(); }
  [[nodiscard]] bool exists(transaction &tx) && {
    return std::move(query_).template exists<Row>(tx);
  }
  [[nodiscard]] publisher<Row> open() && {
    return std::move(query_).template open<Row>();
  }
  [[nodiscard]] publisher<Row> open(transaction &owner) && {
    return std::move(query_).template open<Row>(owner);
  }
  [[nodiscard]] publisher<Row> open_async(const orm_async_config_t &async) && {
    return std::move(query_).template open_async<Row>(async);
  }
private:
  template <typename...> friend class relation;
  explicit projected_selection(query q) noexcept : query_(std::move(q)) {}
  query query_;
};

template <typename... Sources> class relation final {
  template <typename Row>
  static constexpr bool contains = (std::is_same_v<Row, Sources> || ...);
public:
  template <typename Left, typename A, typename Right, typename B>
  [[nodiscard]] auto inner_join(A Left::*left, B Right::*right) && {
    return join(ORM_JOIN_INNER, left, right);
  }
  template <typename Left, typename A, typename Right, typename B>
  [[nodiscard]] auto left_join(A Left::*left, B Right::*right) && {
    return join(ORM_JOIN_LEFT, left, right);
  }

  template <typename Scope, std::size_t N,
            std::enable_if_t<detail::predicate_in_scope<Scope, Sources...>, int> = 0>
  relation &where(const predicate<Scope, N> &expression) & {
    auto terms = expression.borrow();
    auto names = expression.template buffer<std::string>();
    for (std::size_t i = 0; i < terms.size(); ++i) {
      const auto column = terms[i].column;
      names[i] = qualify(expression.terms_[i].table, {column.data, column.len});
      terms[i].column = detail::view(names[i]);
    }
    query_.where_group(terms);
    return *this;
  }
  template <typename Scope, std::size_t N,
            std::enable_if_t<detail::predicate_in_scope<Scope, Sources...>, int> = 0>
  relation where(const predicate<Scope, N> &expression) && {
    return std::move(where(expression));
  }
  template <typename Row, typename Member, typename T, std::enable_if_t<contains<Row>, int> = 0,
            detail::accepts_field<Member, T> = 0>
  relation &where(Member Row::*member, T &&input) & {
    return where(orm::field(member) == std::forward<T>(input));
  }
  template <typename Row, typename Member, typename T, std::enable_if_t<contains<Row>, int> = 0,
            detail::accepts_field<Member, T> = 0>
  relation where(Member Row::*member, T &&input) && {
    return std::move(where(member, std::forward<T>(input)));
  }
  template <typename Row, typename Member>
  relation &group_by(Member Row::*member) & {
    const auto name = qualified_member(member);
    query_.call([&](orm_error_t *error) {
      return orm_query_group_by(query_.native_handle(), detail::view(name), error);
    });
    countable_ = false;
    return *this;
  }
  template <typename Row, typename Member>
  relation group_by(Member Row::*member) && {
    return std::move(group_by(member));
  }
  template <typename Pointer, orm_aggregate_t Function>
  relation &having(detail::aggregate_condition<Pointer, Function> term) & {
    const auto name = qualified_member(term.source, Function);
    query_.call([&](orm_error_t *error) {
      return orm_query_having(query_.native_handle(), Function, detail::view(name),
                              term.comparison, term.value, error);
    });
    countable_ = false;
    return *this;
  }
  template <typename Pointer, orm_aggregate_t Function>
  relation having(detail::aggregate_condition<Pointer, Function> term) && {
    return std::move(having(term));
  }
  template <typename Row, typename Member, typename Direction = order,
            std::enable_if_t<contains<Row> && std::is_object_v<Member>, int> = 0,
            detail::accepts_option<Direction, order> = 0>
  relation &order_by(Member Row::*member, Direction direction = order::asc) & {
    query_.order_by(qualified_member(member), direction);
    countable_ = false;
    return *this;
  }
  template <typename Row, typename Member, typename Direction = order,
            std::enable_if_t<contains<Row> && std::is_object_v<Member>, int> = 0,
            detail::accepts_option<Direction, order> = 0>
  relation order_by(Member Row::*member, Direction direction = order::asc) && {
    return std::move(order_by(member, direction));
  }
  template <typename Row, typename Member, typename Direction = order,
            std::enable_if_t<contains<Row> && std::is_object_v<Member>, int> = 0,
            detail::accepts_option<Direction, order> = 0>
  relation &then_by(Member Row::*member, Direction direction = order::asc) & {
    query_.then_by(qualified_member(member), direction);
    return *this;
  }
  template <typename Row, typename Member, typename Direction = order,
            std::enable_if_t<contains<Row> && std::is_object_v<Member>, int> = 0,
            detail::accepts_option<Direction, order> = 0>
  relation then_by(Member Row::*member, Direction direction = order::asc) && {
    return std::move(then_by(member, direction));
  }
  relation &distinct() & { query_.distinct(); countable_ = false; return *this; }
  relation distinct() && { return std::move(distinct()); }
  relation &limit(std::uint64_t n) & { query_.limit(n); countable_ = false; return *this; }
  relation &offset(std::uint64_t n) & { query_.offset(n); countable_ = false; return *this; }
  relation limit(std::uint64_t n) && { return std::move(limit(n)); }
  relation offset(std::uint64_t n) && { return std::move(offset(n)); }

  [[nodiscard]] std::int64_t count() && { return count_rows(nullptr); }
  [[nodiscard]] std::int64_t count(transaction &tx) && { return count_rows(&tx); }

  template <typename First, typename... Rest>
  [[nodiscard]] auto project(First first, Rest... rest) && {
    using Row = typename First::target_type;
    static_assert((std::is_same_v<Row, typename Rest::target_type> && ...),
                  "project into one DTO type");
    constexpr auto count = 1 + sizeof...(Rest);
    static_assert(count <= detail::model_plan::capacity, "too many projection columns");
    const auto &shape = detail::row_structure<Row>();
    if (shape.field_count != count)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "project every DTO field exactly once");
    // Index by destination field so the plan owns a complete ordered list.
    std::array<std::string, count> names;
    std::array<orm_projection_t, count> columns{};
    std::array<orm_aggregate_t, count> functions{};
    const auto bind = [&](auto item) {
      const auto index = detail::member_index(shape, item.target);
      if (columns[index].alias.data)
        throw status_error(ORM_STATUS_INVALID_ARGUMENT, "duplicate projection field");
      functions[index] = decltype(item)::function;
      names[index] = qualified_member(item.source, functions[index]);
      columns[index] = {detail::view(names[index]), detail::view(shape.fields[index].name)};
    };
    bind(first);
    (bind(rest), ...);
    query_.call([&](orm_error_t *error) {
      if constexpr (First::function != ORM_AGG_NONE || ((Rest::function != ORM_AGG_NONE) || ...))
        return orm_query_project_aggregates(query_.native_handle(), columns.data(),
            functions.data(), static_cast<std::uint32_t>(count), error);
      return orm_query_project(query_.native_handle(), columns.data(),
                               static_cast<std::uint32_t>(count), error);
    });
    return projected_selection<Row>(std::move(query_));
  }

private:
  friend class connection;
  template <typename...> friend class relation;
  explicit relation(query q, bool countable = true) noexcept
      : query_(std::move(q)), countable_(countable) {}

  std::int64_t count_rows(transaction *tx) {
    if (!countable_)
      throw status_error(ORM_STATUS_INVALID_STATE,
                         "count requires a relation without DISTINCT, grouping, HAVING, ordering or pagination");
    return detail::count_rows(std::move(query_), tx);
  }

  static std::string qualify(std::string_view table, std::string_view column) {
    return std::string(table).append(".").append(column);
  }
  template <typename Row, typename Member>
  static std::string qualified_member(Member Row::*member, orm_aggregate_t fn = ORM_AGG_NONE) {
    static_assert(contains<Row>, "column source is absent from this query");
    const auto &plan = detail::mapping_for<Row>();
    const auto index = plan.find(member);
    if (fn != ORM_AGG_NONE && fn != ORM_AGG_COUNT && fn != ORM_AGG_COUNT_DISTINCT &&
        plan.is_boolean(index))
      throw status_error(ORM_STATUS_TYPE_ERROR, "numeric aggregate requires a numeric field");
    return qualify(plan.table_name(), plan.name(index));
  }
  static std::string qualified_member(std::nullptr_t, orm_aggregate_t) { return {}; } // COUNT(*)
  template <typename Left, typename A, typename Right, typename B>
  auto join(orm_join_kind_t kind, A Left::*left, B Right::*right) {
    static_assert(!contains<Right>, "self joins require table aliases");
    static_assert(detail::compatible_columns<A, B>, "incompatible JOIN members");
    const auto source = qualified_member(left);
    const auto &plan = detail::mapping_for<Right>();
    const auto target = plan.name(plan.find(right));
    query_.call([&](orm_error_t *error) {
      return orm_query_join(query_.native_handle(), kind, detail::view(plan.table_name()),
                            detail::view(source), detail::view(target), error);
    });
    return relation<Sources..., Right>(std::move(query_), countable_);
  }
  query query_;
  // Derived only after a successful mutation. None of these clauses can be removed.
  bool countable_;
};

template <typename Row>
relation<Row> connection::from() {
  return relation<Row>(select(detail::mapping_for<Row>().table_name()));
}
} // namespace orm

#endif
