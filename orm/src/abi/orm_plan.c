#include "orm_internal.h"

#include <math.h>
#include <string.h>

static orm_status_t orm_vec_status(stl_status status, orm_error_t *error,
                                   const char *role) {
  orm_status_t mapped;
  if (status == STL_OK)
    return ORM_STATUS_OK;
  mapped = status == STL_CAPACITY_EXCEEDED ? ORM_STATUS_LIMIT_EXCEEDED
                                           : ORM_STATUS_OUT_OF_MEMORY;
  orm_error_set(error, mapped, role);
  return mapped;
}

static orm_status_t orm_validate_identifier(vstr input, size_t max_bytes,
                                            orm_error_t *error,
                                            const char *role,
                                            bool qualified) {
  const orm_status_t status = input.len > max_bytes ? ORM_STATUS_LIMIT_EXCEEDED
      : orm_identifier_status(input, qualified);
  if (status != ORM_STATUS_OK) {
    orm_error_set(error, status, role);
    return status;
  }
  return ORM_STATUS_OK;
}

static orm_status_t orm_copy_identifier(vstr input, size_t max_bytes,
                                        tstr *output, orm_error_t *error,
                                        const char *role, bool qualified) {
  orm_status_t status;
  if (output == NULL) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, role);
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  status = orm_validate_identifier(input, max_bytes, error, role, qualified);
  if (status != ORM_STATUS_OK)
    return status;
  *output = tstr_dup_len(input.data, input.len);
  if (*output == NULL) {
    orm_error_set(error, ORM_STATUS_OUT_OF_MEMORY, role);
    return ORM_STATUS_OUT_OF_MEMORY;
  }
  return ORM_STATUS_OK;
}

static void orm_owned_value_destroy(orm_owned_value *value) {
  if (value == NULL)
    return;
  tstr_freep(&value->bytes);
  memset(value, 0, sizeof(*value));
}

static orm_status_t orm_owned_value_copy(orm_owned_value *output,
                                         orm_value_t input,
                                         orm_query_plan *plan,
                                         const orm_limits *limits,
                                         orm_error_t *error) {
  size_t bytes = 0u;
  const void *data = NULL;
  if (output == NULL || plan == NULL || limits == NULL) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                  "invalid ORM value destination");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  memset(output, 0, sizeof(*output));
  if (input.reserved != 0u) {
    orm_error_set(error, ORM_STATUS_ABI_MISMATCH,
                  "orm_value_t.reserved must be zero");
    return ORM_STATUS_ABI_MISMATCH;
  }
  output->kind = input.kind;
  switch (input.kind) {
    case ORM_VALUE_NULL:
      break;
    case ORM_VALUE_INT64:
      output->data.int64_value = input.data.int64_value;
      break;
    case ORM_VALUE_UINT64:
      output->data.uint64_value = input.data.uint64_value;
      break;
    case ORM_VALUE_DOUBLE:
      output->data.double_value = input.data.double_value;
      break;
    case ORM_VALUE_BOOLEAN:
      if (input.data.boolean_value > 1u) {
        orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                      "boolean ORM parameter must be 0 or 1");
        return ORM_STATUS_INVALID_ARGUMENT;
      }
      output->data.boolean_value = input.data.boolean_value;
      break;
    case ORM_VALUE_TEXT:
      if (!orm_view_valid(input.data.text_value, true)) {
        orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                      "invalid ORM text parameter");
        return ORM_STATUS_INVALID_ARGUMENT;
      }
      data = input.data.text_value.data;
      bytes = input.data.text_value.len;
      break;
    case ORM_VALUE_BLOB:
      if (input.data.blob_value.size != 0u &&
          input.data.blob_value.data == NULL) {
        orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                      "invalid ORM blob parameter");
        return ORM_STATUS_INVALID_ARGUMENT;
      }
      data = input.data.blob_value.data;
      bytes = input.data.blob_value.size;
      break;
    default:
      orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                    "unknown ORM value kind");
      return ORM_STATUS_INVALID_ARGUMENT;
  }
  if (bytes > limits->max_parameter_bytes - plan->parameter_bytes) {
    orm_error_set(error, ORM_STATUS_LIMIT_EXCEEDED,
                  "ORM parameter bytes exceed configured limit");
    return ORM_STATUS_LIMIT_EXCEEDED;
  }
  if (input.kind == ORM_VALUE_TEXT || input.kind == ORM_VALUE_BLOB) {
    output->bytes = tstr_new_len(data, bytes);
    if (output->bytes == NULL) {
      orm_error_set(error, ORM_STATUS_OUT_OF_MEMORY,
                    "copy ORM parameter value");
      return ORM_STATUS_OUT_OF_MEMORY;
    }
  }
  plan->parameter_bytes += bytes;
  return ORM_STATUS_OK;
}

static bool orm_predicates_fit(const orm_query_plan *plan, const orm_limits *limits,
                               size_t additional) {
  const size_t filters = vec_size(&plan->predicates);
  const size_t joins = vec_size(&plan->joins);
  const size_t having = vec_size(&plan->having);
  return filters <= limits->max_predicates && joins <= limits->max_predicates - filters &&
         having <= limits->max_predicates - filters - joins &&
         additional <= limits->max_predicates - filters - joins - having;
}

orm_status_t orm_plan_init(orm_query_plan *plan, orm_query_kind kind,
                           vstr input, const orm_limits *limits,
                           orm_error_t *error) {
  orm_status_t status;
  if (plan == NULL || limits == NULL || !orm_view_valid(input, false)) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                  "invalid ORM query input");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  memset(plan, 0, sizeof(*plan));
  plan->kind = kind;
  if (vec_init_bytes(&plan->columns, sizeof(orm_select_column), _Alignof(orm_select_column),
                     limits->max_columns) != STL_OK ||
      vec_init_bytes(&plan->joins, sizeof(orm_join), _Alignof(orm_join),
                     limits->max_predicates) != STL_OK ||
      vec_init_bytes(&plan->group_by, sizeof(tstr), _Alignof(tstr),
                     limits->max_columns) != STL_OK ||
      vec_init_bytes(&plan->order_by, sizeof(orm_ordering), _Alignof(orm_ordering),
                     limits->max_columns) != STL_OK ||
      vec_init_bytes(&plan->having, sizeof(orm_predicate), _Alignof(orm_predicate),
                     limits->max_predicates) != STL_OK ||
      vec_init_bytes(&plan->assignments, sizeof(orm_assignment),
                     _Alignof(orm_assignment), limits->max_assignments) !=
          STL_OK ||
      vec_init_bytes(&plan->predicates, sizeof(orm_predicate),
                     _Alignof(orm_predicate), limits->max_predicates) !=
          STL_OK ||
      vec_init_bytes(&plan->raw_parameters, sizeof(orm_owned_value),
                     _Alignof(orm_owned_value), limits->max_parameters) !=
          STL_OK) {
    orm_plan_destroy(plan);
    orm_error_set(error, ORM_STATUS_OUT_OF_MEMORY,
                  "initialize ORM query containers");
    return ORM_STATUS_OUT_OF_MEMORY;
  }
  if (kind == ORM_QUERY_RAW) {
    if (input.len > limits->max_query_bytes ||
        memchr(input.data, '\0', input.len) != NULL) {
      orm_plan_destroy(plan);
      orm_error_set(error, input.len > limits->max_query_bytes
                               ? ORM_STATUS_LIMIT_EXCEEDED
                               : ORM_STATUS_INVALID_ARGUMENT,
                    "invalid raw query text");
      return input.len > limits->max_query_bytes ? ORM_STATUS_LIMIT_EXCEEDED
                                                  : ORM_STATUS_INVALID_ARGUMENT;
    }
    plan->raw_sql = tstr_dup_len(input.data, input.len);
    if (plan->raw_sql == NULL) {
      orm_plan_destroy(plan);
      orm_error_set(error, ORM_STATUS_OUT_OF_MEMORY, "copy raw query text");
      return ORM_STATUS_OUT_OF_MEMORY;
    }
  } else {
    status = orm_copy_identifier(input, limits->max_query_bytes, &plan->table,
                                 error, "invalid ORM table name", true);
    if (status != ORM_STATUS_OK) {
      orm_plan_destroy(plan);
      return status;
    }
  }
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

void orm_plan_destroy(orm_query_plan *plan) {
  size_t index;
  if (plan == NULL)
    return;
  orm_select_storage_destroy(plan);
  for (index = 0u; index < vec_size(&plan->assignments); ++index) {
    orm_assignment *value = (orm_assignment *)vec_at(&plan->assignments, index);
    if (value != NULL) {
      tstr_freep(&value->column);
      orm_owned_value_destroy(&value->value);
    }
  }
  for (index = 0u; index < vec_size(&plan->predicates); ++index) {
    orm_predicate *value = (orm_predicate *)vec_at(&plan->predicates, index);
    if (value != NULL) {
      tstr_freep(&value->column);
      orm_owned_value_destroy(&value->value);
    }
  }
  for (index = 0u; index < vec_size(&plan->raw_parameters); ++index)
    orm_owned_value_destroy(
        (orm_owned_value *)vec_at(&plan->raw_parameters, index));
  vec_destroy(&plan->assignments);
  vec_destroy(&plan->predicates);
  vec_destroy(&plan->raw_parameters);
  tstr_freep(&plan->table);
  tstr_freep(&plan->raw_sql);
  memset(plan, 0, sizeof(*plan));
}

orm_status_t orm_plan_select_all(orm_query_plan *plan, orm_error_t *error) {
  if (plan == NULL || plan->kind != ORM_QUERY_SELECT) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "select_all requires a SELECT query");
    return ORM_STATUS_INVALID_STATE;
  }
  orm_columns_clear(plan);
  orm_aggregate_clear(plan);
  plan->select_all = true;
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

orm_status_t orm_plan_add_column(orm_query_plan *plan, vstr column,
                                 const orm_limits *limits,
                                 orm_error_t *error) {
  orm_select_column owned = {0};
  orm_status_t status;
  stl_status pushed;
  if (plan == NULL || limits == NULL || plan->kind != ORM_QUERY_SELECT ||
      orm_plan_aliased(plan) || orm_plan_aggregated(plan)) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "add_column requires a SELECT without aliased columns");
    return ORM_STATUS_INVALID_STATE;
  }
  status = orm_copy_identifier(column, limits->max_query_bytes, &owned.name, error,
                               "invalid ORM column name", true);
  if (status != ORM_STATUS_OK)
    return status;
  pushed = vec_push(&plan->columns, &owned);
  if (pushed != STL_OK) {
    tstr_free(owned.name);
    return orm_vec_status(pushed, error, "too many ORM result columns");
  }
  plan->select_all = false;
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

static orm_status_t orm_copy_expression(orm_aggregate_t function, vstr column,
    const orm_limits *limits, tstr *out, orm_error_t *error) {
  if (!orm_expression_valid(function, column.len)) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "invalid aggregate expression");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  if (function == ORM_AGG_COUNT_ALL) return ORM_STATUS_OK;
  return orm_copy_identifier(column, limits->max_query_bytes, out, error,
                             "invalid expression column", true);
}

static orm_status_t orm_project_columns(orm_query_plan *plan, const orm_projection_t *columns,
    const orm_aggregate_t *functions, uint32_t count, const orm_limits *limits, orm_error_t *error) {
  if (!plan || !limits || !columns || !count) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "missing named projection");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  if (plan->kind != ORM_QUERY_SELECT || vec_size(&plan->columns)) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE, "projection needs an empty SELECT list");
    return ORM_STATUS_INVALID_STATE;
  }
  if (count > limits->max_columns) {
    orm_error_set(error, ORM_STATUS_LIMIT_EXCEEDED, "too many result columns");
    return ORM_STATUS_LIMIT_EXCEEDED;
  }
  for (size_t i = 0; i < count; ++i) {
    orm_select_column column = {0};
    column.function = functions ? functions[i] : ORM_AGG_NONE;
    orm_status_t status = orm_copy_expression(column.function, columns[i].column,
                                               limits, &column.name, error);
    if (status == ORM_STATUS_OK)
      status = orm_copy_identifier(columns[i].alias, limits->max_query_bytes,
          &column.alias, error, "invalid projection alias", false);
    if (status == ORM_STATUS_OK && !orm_alias_available(plan, columns[i].alias)) {
      status = ORM_STATUS_INVALID_ARGUMENT;
      orm_error_set(error, status, "duplicate result alias");
    }
    if (status == ORM_STATUS_OK)
      status = orm_vec_status(vec_push(&plan->columns, &column), error, "append projection");
    if (status != ORM_STATUS_OK) {
      tstr_freep(&column.name);
      tstr_freep(&column.alias);
      orm_columns_clear(plan);
      return status;
    }
  }
  if ((functions || orm_plan_aggregated(plan)) && !orm_aggregate_valid(plan)) {
    orm_columns_clear(plan);
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "projection or ordering outside GROUP BY");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  if (plan->distinct && !orm_order_keys_projected(plan)) {
    orm_columns_clear(plan);
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "DISTINCT requires projected order columns");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  plan->select_all = false;
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

orm_status_t orm_plan_project(orm_query_plan *plan, const orm_projection_t *columns,
                              uint32_t count, const orm_limits *limits, orm_error_t *error) {
  return orm_project_columns(plan, columns, NULL, count, limits, error);
}

orm_status_t orm_plan_project_aggregates(orm_query_plan *plan, const orm_projection_t *columns,
    const orm_aggregate_t *functions, uint32_t count, const orm_limits *limits, orm_error_t *error) {
  if (!functions) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "missing aggregate functions");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  return orm_project_columns(plan, columns, functions, count, limits, error);
}

orm_status_t orm_plan_group_by(orm_query_plan *plan, vstr column,
                               const orm_limits *limits, orm_error_t *error) {
  if (!plan || !limits || plan->kind != ORM_QUERY_SELECT || vec_size(&plan->columns) ||
      plan->select_all) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE, "GROUP BY must precede the SELECT list");
    return ORM_STATUS_INVALID_STATE;
  }
  tstr key = NULL;
  orm_status_t status = orm_copy_identifier(column, limits->max_query_bytes, &key,
                                             error, "invalid grouping column", true);
  if (status != ORM_STATUS_OK) return status;
  if (orm_has_group_key(plan, column)) {
    tstr_free(key);
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "repeated grouping column");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  status = orm_vec_status(vec_push(&plan->group_by, &key), error, "append grouping column");
  if (status != ORM_STATUS_OK) tstr_free(key);
  else orm_error_set(error, ORM_STATUS_OK, NULL);
  return status;
}

orm_status_t orm_plan_having(orm_query_plan *plan, orm_aggregate_t function, vstr column,
    orm_compare_t comparison, orm_value_t value, const orm_limits *limits, orm_error_t *error) {
  if (!plan || !limits || plan->kind != ORM_QUERY_SELECT || vec_size(&plan->columns) ||
      plan->select_all) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE, "HAVING must precede the SELECT list");
    return ORM_STATUS_INVALID_STATE;
  }
  if (!orm_having_valid(function, comparison, value.kind)) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "invalid HAVING comparison");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  if (value.kind == ORM_VALUE_DOUBLE && !isfinite(value.data.double_value)) {
    orm_error_set(error, ORM_STATUS_OUT_OF_RANGE, "non-finite HAVING value");
    return ORM_STATUS_OUT_OF_RANGE;
  }
  if (!orm_predicates_fit(plan, limits, 1u)) {
    orm_error_set(error, ORM_STATUS_LIMIT_EXCEEDED, "HAVING exceeds predicate limit");
    return ORM_STATUS_LIMIT_EXCEEDED;
  }
  orm_predicate term = {0};
  term.function = function;
  term.comparison = comparison;
  orm_status_t status = orm_copy_expression(function, column, limits, &term.column, error);
  if (status == ORM_STATUS_OK)
    status = orm_owned_value_copy(&term.value, value, plan, limits, error);
  if (status == ORM_STATUS_OK)
    status = orm_vec_status(vec_push(&plan->having, &term), error, "append HAVING");
  if (status != ORM_STATUS_OK) tstr_freep(&term.column);
  else orm_error_set(error, ORM_STATUS_OK, NULL);
  return status;
}

orm_status_t orm_plan_join(orm_query_plan *plan, orm_join_kind_t kind, vstr table,
                           vstr left, vstr right, const orm_limits *limits, orm_error_t *error) {
  if (!plan || !limits || plan->kind != ORM_QUERY_SELECT) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE, "join requires SELECT");
    return ORM_STATUS_INVALID_STATE;
  }
  if (!orm_predicates_fit(plan, limits, 1u)) {
    orm_error_set(error, ORM_STATUS_LIMIT_EXCEEDED, "JOIN exceeds predicate limit");
    return ORM_STATUS_LIMIT_EXCEEDED;
  }
  orm_join item = {0};
  item.kind = kind;
  orm_status_t status = orm_copy_identifier(table, limits->max_query_bytes,
      &item.table, error, "invalid JOIN table", true);
  if (status == ORM_STATUS_OK)
    status = orm_copy_identifier(left, limits->max_query_bytes, &item.left,
                                 error, "invalid JOIN source", true);
  if (status == ORM_STATUS_OK)
    status = orm_copy_identifier(right, limits->max_query_bytes, &item.right,
                                 error, "invalid JOIN target", false);
  if (status == ORM_STATUS_OK && !orm_join_valid(plan, &item)) {
    status = ORM_STATUS_INVALID_ARGUMENT;
    orm_error_set(error, status, "invalid JOIN kind, repeated table or unknown source");
  }
  if (status == ORM_STATUS_OK)
    status = orm_vec_status(vec_push(&plan->joins, &item), error, "append JOIN");
  if (status != ORM_STATUS_OK) orm_join_destroy(&item);
  else orm_error_set(error, ORM_STATUS_OK, NULL);
  return status;
}

static orm_status_t orm_plan_assign(orm_query_plan *plan, vstr column,
                                    orm_assignment_op_t operation, orm_value_t value,
                                    const orm_limits *limits, orm_error_t *error) {
  orm_assignment assignment;
  orm_status_t status;
  stl_status pushed;
  if (plan == NULL || limits == NULL ||
      (plan->kind != ORM_QUERY_INSERT && plan->kind != ORM_QUERY_UPDATE)) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "set requires an INSERT or UPDATE query");
    return ORM_STATUS_INVALID_STATE;
  }
  memset(&assignment, 0, sizeof(assignment));
  assignment.operation = operation;
  status = orm_copy_identifier(column, limits->max_query_bytes,
                               &assignment.column, error,
                               "invalid ORM assignment column", false);
  if (status != ORM_STATUS_OK)
    return status;
  if (plan->kind == ORM_QUERY_UPDATE && orm_assignment_exists(plan, column)) {
    tstr_free(assignment.column);
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "repeated UPDATE column");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  status = orm_owned_value_copy(&assignment.value, value, plan, limits, error);
  if (status == ORM_STATUS_OK && operation != ORM_ASSIGN_SET &&
      !orm_amount_positive(&assignment.value)) {
    status = ORM_STATUS_OUT_OF_RANGE;
    orm_error_set(error, status, "adjustment amount must be positive and finite");
  }
  if (status != ORM_STATUS_OK) {
    tstr_free(assignment.column);
    return status;
  }
  pushed = vec_push(&plan->assignments, &assignment);
  if (pushed != STL_OK) {
    plan->parameter_bytes -= tstr_len(assignment.value.bytes);
    tstr_free(assignment.column);
    orm_owned_value_destroy(&assignment.value);
    return orm_vec_status(pushed, error, "too many ORM assignments");
  }
  if (operation != ORM_ASSIGN_SET) plan->has_adjustments = true;
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

orm_status_t orm_plan_add_assignment(orm_query_plan *plan, vstr column,
                                     orm_value_t value,
                                     const orm_limits *limits,
                                     orm_error_t *error) {
  return orm_plan_assign(plan, column, ORM_ASSIGN_SET, value, limits, error);
}

orm_status_t orm_plan_adjust(orm_query_plan *plan, vstr column,
                             orm_assignment_op_t operation, orm_value_t amount,
                             const orm_limits *limits, orm_error_t *error) {
  if (!plan || plan->kind != ORM_QUERY_UPDATE) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE, "adjust requires an UPDATE query");
    return ORM_STATUS_INVALID_STATE;
  }
  const orm_status_t status = orm_adjustment_kind(operation, amount.kind);
  if (status != ORM_STATUS_OK) {
    orm_error_set(error, status, "adjust requires ADD or SUBTRACT and a numeric amount");
    return status;
  }
  return orm_plan_assign(plan, column, operation, amount, limits, error);
}

orm_status_t orm_plan_add_predicate(orm_query_plan *plan, vstr column,
                                    orm_compare_t comparison,
                                    orm_value_t value,
                                    const orm_limits *limits,
                                    orm_error_t *error) {
  orm_predicate predicate;
  orm_status_t status;
  stl_status pushed;
  if (plan == NULL || limits == NULL || plan->kind == ORM_QUERY_INSERT ||
      plan->kind == ORM_QUERY_RAW || comparison < ORM_COMPARE_EQUAL ||
      comparison > ORM_COMPARE_NOT_LIKE) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "where requires SELECT, UPDATE, or DELETE");
    return ORM_STATUS_INVALID_STATE;
  }
  if (!orm_predicates_fit(plan, limits, 1u)) {
    orm_error_set(error, ORM_STATUS_LIMIT_EXCEEDED, "too many ORM predicates");
    return ORM_STATUS_LIMIT_EXCEEDED;
  }
  memset(&predicate, 0, sizeof(predicate));
  status = orm_copy_identifier(column, limits->max_query_bytes,
                               &predicate.column, error,
                               "invalid ORM predicate column", true);
  if (status != ORM_STATUS_OK)
    return status;
  predicate.comparison = comparison;
  status = orm_owned_value_copy(&predicate.value, value, plan, limits, error);
  if (status != ORM_STATUS_OK) {
    tstr_free(predicate.column);
    return status;
  }
  pushed = vec_push(&plan->predicates, &predicate);
  if (pushed != STL_OK) {
    plan->parameter_bytes -= tstr_len(predicate.value.bytes);
    tstr_free(predicate.column);
    orm_owned_value_destroy(&predicate.value);
    return orm_vec_status(pushed, error, "too many ORM predicates");
  }
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

static void orm_plan_rollback_predicates(orm_query_plan *plan,
                                         size_t predicate_count,
                                         size_t parameter_bytes) {
  while (vec_size(&plan->predicates) > predicate_count) {
    orm_predicate predicate;
    memset(&predicate, 0, sizeof(predicate));
    if (vec_pop(&plan->predicates, &predicate) != STL_OK)
      break;
    tstr_free(predicate.column);
    orm_owned_value_destroy(&predicate.value);
  }
  plan->parameter_bytes = parameter_bytes;
}

orm_status_t orm_plan_add_conditions(orm_query_plan *plan,
                                     const orm_condition_t *terms,
                                     uint32_t count, const orm_limits *limits,
                                     orm_error_t *error) {
  orm_group_state state = {0};
  if (!plan || !limits || !terms || count == 0u) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "missing SELECT conditions");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  if (plan->kind != ORM_QUERY_SELECT) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE, "where_group requires SELECT");
    return ORM_STATUS_INVALID_STATE;
  }
  const size_t start = vec_size(&plan->predicates);
  const size_t bytes = plan->parameter_bytes;
  if (!orm_predicates_fit(plan, limits, count)) {
    orm_error_set(error, ORM_STATUS_LIMIT_EXCEEDED, "too many SELECT conditions");
    return ORM_STATUS_LIMIT_EXCEEDED;
  }
  for (size_t i = 0; i < count; ++i) {
    const orm_condition_t *term = &terms[i];
    if (!orm_group_advance(&state, term->group, i, count) ||
        term->comparison < ORM_COMPARE_EQUAL || term->comparison > ORM_COMPARE_NOT_LIKE ||
        (term->value.kind == ORM_VALUE_NULL && term->comparison != ORM_COMPARE_EQUAL &&
         term->comparison != ORM_COMPARE_NOT_EQUAL)) {
      orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "invalid SELECT condition group");
      return ORM_STATUS_INVALID_ARGUMENT;
    }
  }
  for (size_t i = 0; i < count; ++i) {
    const orm_condition_t *term = &terms[i];
    const orm_status_t status = orm_plan_add_predicate(
        plan, term->column, term->comparison, term->value, limits, error);
    if (status != ORM_STATUS_OK) {
      orm_plan_rollback_predicates(plan, start, bytes);
      return status;
    }
    orm_predicate *stored = vec_at(&plan->predicates, start + i);
    stored->group = term->group;
  }
  if (state.pairs != 0u) plan->has_groups = true;
  return ORM_STATUS_OK;
}

orm_status_t orm_plan_add_key(orm_query_plan *plan,
                              const orm_key_part_t *parts,
                              uint32_t part_count, const orm_limits *limits,
                              orm_error_t *error) {
  size_t index;
  size_t other;
  size_t predicate_count;
  size_t parameter_bytes;
  orm_status_t status;
  if (plan == NULL || limits == NULL || plan->kind == ORM_QUERY_INSERT ||
      plan->kind == ORM_QUERY_RAW) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "where_key requires SELECT, UPDATE, or DELETE");
    return ORM_STATUS_INVALID_STATE;
  }
  if (parts == NULL || part_count == 0u) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                  "composite key must contain at least one part");
    return ORM_STATUS_INVALID_ARGUMENT;
  }

  predicate_count = vec_size(&plan->predicates);
  if (!orm_predicates_fit(plan, limits, part_count)) {
    orm_error_set(error, ORM_STATUS_LIMIT_EXCEEDED,
                  "composite key exceeds configured predicate limit");
    return ORM_STATUS_LIMIT_EXCEEDED;
  }
  for (index = 0u; index < (size_t)part_count; ++index) {
    status = orm_validate_identifier(parts[index].column,
                                     limits->max_query_bytes, error,
                                     "invalid ORM key column", true);
    if (status != ORM_STATUS_OK)
      return status;
    for (other = 0u; other < index; ++other) {
      if (parts[index].column.len == parts[other].column.len &&
          memcmp(parts[index].column.data, parts[other].column.data,
                 parts[index].column.len) == 0) {
        orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                      "composite key columns must be unique");
        return ORM_STATUS_INVALID_ARGUMENT;
      }
    }
  }

  parameter_bytes = plan->parameter_bytes;
  for (index = 0u; index < (size_t)part_count; ++index) {
    status = orm_plan_add_predicate(plan, parts[index].column,
                                    ORM_COMPARE_EQUAL, parts[index].value,
                                    limits, error);
    if (status != ORM_STATUS_OK) {
      orm_plan_rollback_predicates(plan, predicate_count, parameter_bytes);
      return status;
    }
  }
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

orm_status_t orm_plan_add_bind(orm_query_plan *plan, orm_value_t value,
                               const orm_limits *limits,
                               orm_error_t *error) {
  orm_owned_value owned;
  orm_status_t status;
  stl_status pushed;
  if (plan == NULL || limits == NULL || plan->kind != ORM_QUERY_RAW) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "bind requires a raw query");
    return ORM_STATUS_INVALID_STATE;
  }
  status = orm_owned_value_copy(&owned, value, plan, limits, error);
  if (status != ORM_STATUS_OK)
    return status;
  pushed = vec_push(&plan->raw_parameters, &owned);
  if (pushed != STL_OK) {
    plan->parameter_bytes -= tstr_len(owned.bytes);
    orm_owned_value_destroy(&owned);
    return orm_vec_status(pushed, error, "too many raw query parameters");
  }
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

orm_status_t orm_plan_distinct(orm_query_plan *plan, orm_error_t *error) {
  if (!plan || plan->kind != ORM_QUERY_SELECT) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE, "distinct requires SELECT");
    return ORM_STATUS_INVALID_STATE;
  }
  /* Named projections are complete. A column-at-a-time builder can still
   * add missing keys up to execution. */
  if (orm_plan_aliased(plan) && !orm_order_keys_projected(plan)) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "DISTINCT requires projected order columns");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  plan->distinct = true;
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

static orm_status_t orm_plan_order(orm_query_plan *plan, vstr column,
    orm_order_t order, bool append, const orm_limits *limits, orm_error_t *error) {
  if (plan == NULL || limits == NULL || plan->kind != ORM_QUERY_SELECT ||
      (order != ORM_ORDER_ASCENDING && order != ORM_ORDER_DESCENDING)) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "ordering requires a SELECT query and valid direction");
    return ORM_STATUS_INVALID_STATE;
  }
  const size_t count = vec_size(&plan->order_by);
  if (append && !count) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE, "then_by requires order_by");
    return ORM_STATUS_INVALID_STATE;
  }
  orm_ordering key = {NULL, order};
  orm_status_t status = orm_copy_identifier(column, limits->max_query_bytes, &key.column,
                                             error, "invalid ORM order column", true);
  if (status != ORM_STATUS_OK) return status;
  const char *reason = NULL;
  if (append && orm_has_order_key(plan, column))
    reason = "repeated order column";
  else if (orm_plan_aliased(plan)) {
    if (orm_plan_aggregated(plan) && !orm_has_group_key(plan, column))
      reason = "ordering outside GROUP BY";
    else if (plan->distinct && !orm_projects_key(plan, column))
      reason = "DISTINCT requires projected order columns";
  }
  if (reason) {
    tstr_free(key.column);
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, reason);
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  if (append || !count) {
    status = orm_vec_status(vec_push(&plan->order_by, &key), error, "too many order columns");
    if (status != ORM_STATUS_OK) {
      tstr_free(key.column);
      return status;
    }
  } else {
    /* Reuse the first slot so replacing a full list cannot require growth. */
    while (vec_size(&plan->order_by) > 1u) {
      orm_ordering last;
      if (vec_pop(&plan->order_by, &last) != STL_OK) {
        tstr_free(key.column);
        orm_error_set(error, ORM_STATUS_INTERNAL_ERROR, "invalid order storage");
        return ORM_STATUS_INTERNAL_ERROR;
      }
      tstr_free(last.column);
    }
    orm_ordering *first = vec_at(&plan->order_by, 0u);
    tstr_free(first->column);
    *first = key;
  }
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

orm_status_t orm_plan_set_order(orm_query_plan *plan, vstr column,
    orm_order_t order, const orm_limits *limits, orm_error_t *error) {
  return orm_plan_order(plan, column, order, false, limits, error);
}

orm_status_t orm_plan_then_by(orm_query_plan *plan, vstr column,
    orm_order_t order, const orm_limits *limits, orm_error_t *error) {
  return orm_plan_order(plan, column, order, true, limits, error);
}
