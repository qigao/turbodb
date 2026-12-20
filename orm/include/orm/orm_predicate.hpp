#ifndef ORM_PREDICATE_HPP
#define ORM_PREDICATE_HPP

#include "orm_model.hpp"

#include <initializer_list>
#include <iterator>
#include <limits>
#include <vector>

// NativeSourceIR emits these tags in the generated C header. Predicates only
// need type identity, never the generated storage layout.
struct databind_native_text;
struct databind_native_bytes;

namespace orm {
template <typename Row> class selection;
template <typename... Sources> class relation;
template <typename Row, typename Member> class field_ref;

namespace detail {
template <typename Member>
inline constexpr bool text_field = std::is_same_v<Member, tstr> ||
    std::is_same_v<Member, ::databind_native_text>;
template <typename Member>
inline constexpr bool bytes_field = std::is_same_v<Member, ::databind_native_bytes> ||
    (std::is_array_v<Member> && std::is_same_v<std::remove_extent_t<Member>, unsigned char>);

template <typename Member, typename Input>
inline constexpr bool field_input =
    std::is_same_v<Member, bool> ? std::is_same_v<Input, bool> :
    std::is_integral_v<Member> ? std::is_integral_v<Input> && !std::is_same_v<Input, bool> :
    std::is_floating_point_v<Member> ? std::is_arithmetic_v<Input> && !std::is_same_v<Input, bool> :
    text_field<Member> ? std::is_same_v<Input, vstr> || std::is_same_v<Input, std::string> ||
        std::is_same_v<Input, std::string_view> || std::is_same_v<Input, const char *> ||
        std::is_same_v<Input, char *> :
    std::is_same_v<Input, orm_blob_t> && bytes_field<Member>;

template <typename Member, typename Input>
using accepts_field = std::enable_if_t<field_input<Member, std::decay_t<Input>>, int>;

template <typename T>
using numeric_member = std::enable_if_t<std::is_arithmetic_v<T> &&
    !std::is_same_v<std::remove_cv_t<T>, bool>, int>;

template <typename Member, typename Input>
using accepts_order = std::enable_if_t<field_input<Member, std::decay_t<Input>> &&
    !std::is_same_v<Member, bool> && !bytes_field<Member>, int>;

// The iterator value type also covers containers with proxy references,
// notably vector<bool>. A string is one value, never a range of integers.
template <typename Range>
using set_value = typename std::iterator_traits<decltype(
    std::begin(std::declval<const Range &>()))>::value_type;
template <typename Member, typename Range, typename = decltype(std::end(std::declval<const Range &>()))>
using accepts_set = std::enable_if_t<
    !std::is_convertible_v<const Range &, std::string_view> &&
    std::is_integral_v<decltype(std::size(std::declval<const Range &>()))> &&
    field_input<Member, std::decay_t<set_value<Range>>>, int>;

// Provides an element type for an empty braced list. Nonempty lists deduce T.
template <typename Member>
using set_element = std::conditional_t<text_field<Member>, std::string_view,
    std::conditional_t<bytes_field<Member>, orm_blob_t, Member>>;

template <typename Member, typename Input>
orm_value_t field_value(const model_plan &plan, std::size_t i, Input &&input) {
  if constexpr (std::is_floating_point_v<Member>) {
    const long double n = input;
    if (n < std::numeric_limits<Member>::lowest() || n > std::numeric_limits<Member>::max())
      throw status_error(ORM_STATUS_OUT_OF_RANGE, "floating point field out of range");
    return plan.checked_value(i, value(static_cast<Member>(input)));
  } else {
    if constexpr (bytes_field<Member>) {
      if (input.size && !input.data)
        throw status_error(ORM_STATUS_INVALID_ARGUMENT, "missing byte field data");
      if constexpr (std::is_array_v<Member>) {
        if (input.size != sizeof(Member))
          throw status_error(ORM_STATUS_INVALID_ARGUMENT, "fixed byte field length mismatch");
      }
    }
    return plan.checked_value(i, value(std::forward<Input>(input)));
  }
}

// Keep a single row type for a homogeneous expression. A join must contain
// every leaf of a mixed expression before it can accept that filter.
template <typename Left, typename Right> struct predicate_sources {};
template <typename Row, typename... Sources>
inline constexpr bool predicate_in_scope = (std::is_same_v<Row, Sources> || ...);
template <typename Left, typename Right, typename... Sources>
inline constexpr bool predicate_in_scope<predicate_sources<Left, Right>, Sources...> =
    predicate_in_scope<Left, Sources...> && predicate_in_scope<Right, Sources...>;

// Save bytes, never a pointer into another term. Rebuild the borrowed C view
// only while the complete expression is being copied into the query plan.
struct predicate_term {
  std::string_view table; // Borrowed from the same static mapping as the column.
  orm_condition_t condition{};
  std::string bytes;

  void assign(const model_plan &plan, std::size_t index, orm_compare_t comparison, orm_value_t value) {
    table = plan.table_name();
    condition.column = view(plan.name(index));
    condition.comparison = comparison;
    condition.value = save_parameter(value, bytes);
  }
  orm_condition_t borrow() const noexcept {
    auto term = condition;
    term.value = borrow_parameter(term.value, bytes);
    return term;
  }
};

// A zero extent denotes storage sized by a nonempty input range. Ordinary
// expressions retain their fixed-size arrays, including when saved by value.
inline constexpr std::size_t dynamic_terms = 0;
} // namespace detail

template <typename Row, std::size_t N> class predicate final {
  static_assert(N <= UINT32_MAX, "invalid predicate count");
public:
  template <std::size_t M, typename Other>
  auto operator&&(predicate<Other, M> right) const & { return predicate(*this).join(std::move(right), false); }
  template <std::size_t M, typename Other>
  auto operator&&(predicate<Other, M> right) && { return join(std::move(right), false); }
  template <std::size_t M, typename Other>
  auto operator||(predicate<Other, M> right) const & { return predicate(*this).join(std::move(right), true); }
  template <std::size_t M, typename Other>
  auto operator||(predicate<Other, M> right) && { return join(std::move(right), true); }

private:
  template <typename, std::size_t> friend class predicate;
  template <typename, typename> friend class field_ref;
  friend class selection<Row>;
  template <typename...> friend class relation;
  predicate() = default;

  std::size_t size() const {
    if constexpr (N == detail::dynamic_terms) {
      if (terms_.empty())
        throw status_error(ORM_STATUS_INVALID_STATE, "empty or moved predicate");
    }
    return terms_.size();
  }
  template <typename T> auto buffer() const {
    if constexpr (N == detail::dynamic_terms) return std::vector<T>(size());
    else return std::array<T, N>{};
  }
  auto borrow() const {
    auto terms = buffer<orm_condition_t>();
    for (std::size_t i = 0; i < terms.size(); ++i) terms[i] = terms_[i].borrow();
    return terms;
  }

  template <typename Other, std::size_t M>
  auto join(predicate<Other, M> &&right, bool disjunction) {
    static_assert(M <= UINT32_MAX - N, "too many predicate terms");
    using Scope = std::conditional_t<std::is_same_v<Row, Other>, Row,
                                     detail::predicate_sources<Row, Other>>;
    constexpr auto extent = N == detail::dynamic_terms || M == detail::dynamic_terms
        ? detail::dynamic_terms : N + M;
    predicate<Scope, extent> result;
    const auto left_count = size();
    const auto right_count = right.size();
    if constexpr (extent == detail::dynamic_terms) {
      if (right_count > UINT32_MAX - left_count ||
          left_count + right_count > result.terms_.max_size())
        throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "too many predicate terms");
      result.terms_.resize(left_count + right_count);
    }
    for (std::size_t i = 0; i < left_count; ++i)
      result.terms_[i] = std::move(terms_[i]);
    for (std::size_t i = 0; i < right_count; ++i)
      result.terms_[left_count + i] = std::move(right.terms_[i]);
    // AND already binds more tightly. Enclose every OR, including the root,
    // to preserve grouping when where_key or another where follows.
    if (disjunction) {
      result.terms_[left_count].condition.group.join_or = 1;
      ++result.terms_.front().condition.group.opens;
      ++result.terms_.back().condition.group.closes;
    }
    return result;
  }
  std::conditional_t<N == detail::dynamic_terms, std::vector<detail::predicate_term>,
                     std::array<detail::predicate_term, N>> terms_{};
};

template <typename Row, typename Member> class field_ref final {
public:
  explicit field_ref(Member Row::*member) : index_(detail::mapping_for<Row>().find(member)) {}

  template <typename T, detail::accepts_field<Member, T> = 0>
  auto operator==(T &&v) const { return compare(ORM_COMPARE_EQUAL, std::forward<T>(v)); }
  template <typename T, detail::accepts_field<Member, T> = 0>
  auto operator!=(T &&v) const { return compare(ORM_COMPARE_NOT_EQUAL, std::forward<T>(v)); }
  template <typename T, detail::accepts_order<Member, T> = 0>
  auto operator<(T &&v) const { return compare(ORM_COMPARE_LESS, std::forward<T>(v)); }
  template <typename T, detail::accepts_order<Member, T> = 0>
  auto operator<=(T &&v) const { return compare(ORM_COMPARE_LESS_EQUAL, std::forward<T>(v)); }
  template <typename T, detail::accepts_order<Member, T> = 0>
  auto operator>(T &&v) const { return compare(ORM_COMPARE_GREATER, std::forward<T>(v)); }
  template <typename T, detail::accepts_order<Member, T> = 0>
  auto operator>=(T &&v) const { return compare(ORM_COMPARE_GREATER_EQUAL, std::forward<T>(v)); }
  template <typename Range, detail::accepts_set<Member, Range> = 0>
  auto in(const Range &values) const { return membership(values, false); }
  template <typename T = detail::set_element<Member>, detail::accepts_field<Member, T> = 0>
  auto in(std::initializer_list<T> values) const { return membership(values, false); }
  template <typename Range, detail::accepts_set<Member, Range> = 0>
  auto not_in(const Range &values) const { return membership(values, true); }
  template <typename T = detail::set_element<Member>, detail::accepts_field<Member, T> = 0>
  auto not_in(std::initializer_list<T> values) const { return membership(values, true); }
  template <typename Low, typename High, detail::accepts_order<Member, Low> = 0,
            detail::accepts_order<Member, High> = 0>
  auto between(Low &&low, High &&high) const {
    return (*this >= std::forward<Low>(low)) && (*this <= std::forward<High>(high));
  }
  template <typename Low, typename High, detail::accepts_order<Member, Low> = 0,
            detail::accepts_order<Member, High> = 0>
  auto not_between(Low &&low, High &&high) const {
    return (*this < std::forward<Low>(low)) || (*this > std::forward<High>(high));
  }
  template <typename T, std::enable_if_t<detail::text_field<Member> &&
      detail::field_input<Member, std::decay_t<T>>, int> = 0>
  auto like(T &&v) const { return compare(ORM_COMPARE_LIKE, std::forward<T>(v)); }
  template <typename T, std::enable_if_t<detail::text_field<Member> &&
      detail::field_input<Member, std::decay_t<T>>, int> = 0>
  auto not_like(T &&v) const { return compare(ORM_COMPARE_NOT_LIKE, std::forward<T>(v)); }
  auto is_null() const { return make(ORM_COMPARE_EQUAL, orm_null()); }
  auto is_not_null() const { return make(ORM_COMPARE_NOT_EQUAL, orm_null()); }
private:
  template <typename Range>
  auto membership(const Range &values, bool negated) const {
    const auto length = std::size(values);
    if (length <= 0)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "membership requires a nonempty range");
    predicate<Row, detail::dynamic_terms> result;
    auto &terms = result.terms_;
    if (static_cast<std::uintmax_t>(length) > UINT32_MAX ||
        static_cast<std::uintmax_t>(length) > terms.max_size())
      throw status_error(ORM_STATUS_LIMIT_EXCEEDED, "too many membership values");
    const auto count = static_cast<std::size_t>(length);
    const auto &plan = detail::mapping_for<Row>();
    const auto op = negated ? ORM_COMPARE_NOT_EQUAL : ORM_COMPARE_EQUAL;
    terms.reserve(count);
    for (const detail::set_value<Range> &item : values) {
      if (terms.size() == count)
        throw status_error(ORM_STATUS_INVALID_ARGUMENT, "inconsistent membership range size");
      auto &term = terms.emplace_back();
      term.assign(plan, index_, op, detail::field_value<Member>(plan, index_, item));
      if (!negated && terms.size() > 1) term.condition.group.join_or = 1;
    }
    if (terms.size() != count)
      throw status_error(ORM_STATUS_INVALID_ARGUMENT, "inconsistent membership range size");
    // A single flat OR group avoids nesting once per input. Inequalities
    // already bind as an AND group even inside an outer disjunction.
    if (!negated && count > 1) {
      terms.front().condition.group.opens = 1;
      terms.back().condition.group.closes = 1;
    }
    return result;
  }

  predicate<Row, 1> make(orm_compare_t op, orm_value_t v) const {
    predicate<Row, 1> result;
    result.terms_[0].assign(detail::mapping_for<Row>(), index_, op, v);
    return result;
  }
  template <typename T>
  predicate<Row, 1> compare(orm_compare_t op, T &&v) const {
    const auto &plan = detail::mapping_for<Row>();
    if (op != ORM_COMPARE_EQUAL && op != ORM_COMPARE_NOT_EQUAL && plan.is_boolean(index_))
      throw status_error(ORM_STATUS_TYPE_ERROR, "Boolean fields only support equality comparisons");
    return make(op, detail::field_value<Member>(plan, index_, std::forward<T>(v)));
  }
  std::size_t index_;
};

template <typename Row, typename Member, std::enable_if_t<
    detail::has_model<Row> && std::is_object_v<Member>, int> = 0>
[[nodiscard]] field_ref<Row, Member> field(Member Row::*member) {
  return field_ref<Row, Member>(member);
}
} // namespace orm

#endif
