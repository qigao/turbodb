#ifndef ORM_TEST_COMPARISON_CASES_H
#define ORM_TEST_COMPARISON_CASES_H

#include "orm_internal.h"

#include <tinytest.h>
#include <string.h>

/* One plan for all renderers. NULL tests between bindings must not shift the
 * pattern parameters, and the leading OR must stay inside its own group. */
static inline orm_status_t orm_test_add_comparisons(
    orm_query_plan *plan, const orm_limits *limits, orm_error_t *error) {
  const orm_condition_t terms[] = {
      {VSTR_LIT("n"), ORM_COMPARE_EQUAL, orm_i64(5), {0}},
      {VSTR_LIT("n"), ORM_COMPARE_NOT_EQUAL, orm_i64(0), {0}},
      {VSTR_LIT("n"), ORM_COMPARE_LESS, orm_i64(8), {0}},
      {VSTR_LIT("n"), ORM_COMPARE_LESS_EQUAL, orm_i64(7), {0}},
      {VSTR_LIT("n"), ORM_COMPARE_GREATER, orm_i64(2), {0}},
      {VSTR_LIT("n"), ORM_COMPARE_GREATER_EQUAL, orm_i64(3), {0}},
      {VSTR_LIT("n"), ORM_COMPARE_NOT_EQUAL, orm_null(), {0}},
      {VSTR_LIT("label"), ORM_COMPARE_EQUAL, orm_null(), {0, 1, 0}},
      {VSTR_LIT("label"), ORM_COMPARE_LIKE, orm_text_v(VSTR_LIT("a%")), {1, 1, 0}},
      {VSTR_LIT("label"), ORM_COMPARE_NOT_LIKE, orm_text_v(VSTR_LIT("ab_")), {0, 0, 2}}};
  return orm_plan_add_conditions(plan, terms, (uint32_t)(sizeof(terms) / sizeof(terms[0])),
                                 limits, error);
}

static inline void orm_test_check_comparison_parameters(
    const orm_owned_value *const *values, size_t count) {
  const int64_t numbers[] = {5, 0, 8, 7, 2, 3};
  check_equal(count, (size_t)8);
  for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); ++i) {
    check_equal(values[i]->kind, ORM_VALUE_INT64);
    check_equal(values[i]->data.int64_value, numbers[i]);
  }
  check_equal(values[6]->kind, ORM_VALUE_TEXT);
  check_equal(values[7]->kind, ORM_VALUE_TEXT);
  check_equal(strcmp(values[6]->bytes, "a%"), 0);
  check_equal(strcmp(values[7]->bytes, "ab_"), 0);
}

#endif
