#include "orm_sql_render.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static orm_status_t orm_sql_append(orm_sql_query *query,
                                   const orm_limits *limits,
                                   const char *bytes, size_t size,
                                   orm_error_t *error) {
  tstr next;
  if (query == NULL || limits == NULL ||
      (size != 0u && bytes == NULL)) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                  "invalid SQL render fragment");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  if (size > limits->max_query_bytes ||
      tstr_len(query->text) > limits->max_query_bytes - size) {
    orm_error_set(error, ORM_STATUS_LIMIT_EXCEEDED,
                  "SQL query exceeds max_query_bytes");
    return ORM_STATUS_LIMIT_EXCEEDED;
  }
  next = tstr_cat_len(query->text, bytes, size);
  if (next == NULL) {
    orm_error_set(error, ORM_STATUS_OUT_OF_MEMORY, "append SQL fragment");
    return ORM_STATUS_OUT_OF_MEMORY;
  }
  query->text = next;
  return ORM_STATUS_OK;
}

static orm_status_t orm_sql_append_cstr(orm_sql_query *query,
                                        const orm_limits *limits,
                                        const char *text,
                                        orm_error_t *error) {
  return orm_sql_append(query, limits, text, strlen(text), error);
}

static orm_status_t orm_sql_append_tstr(orm_sql_query *query,
                                        const orm_limits *limits, tstr text,
                                        orm_error_t *error) {
  return orm_sql_append(query, limits, text, tstr_len(text), error);
}

static orm_status_t orm_sql_append_u64(orm_sql_query *query,
                                       const orm_limits *limits,
                                       uint64_t value,
                                       orm_error_t *error) {
  char buffer[32];
  const int length = snprintf(buffer, sizeof(buffer), "%" PRIu64, value);
  if (length <= 0 || (size_t)length >= sizeof(buffer)) {
    orm_error_set(error, ORM_STATUS_INTERNAL_ERROR,
                  "format SQL integer failed");
    return ORM_STATUS_INTERNAL_ERROR;
  }
  return orm_sql_append(query, limits, buffer, (size_t)length, error);
}

static orm_status_t orm_sql_push_parameter(
    orm_sql_query *query, const orm_limits *limits, orm_sql_dialect dialect,
    const orm_owned_value *value, orm_error_t *error) {
  char placeholder[32];
  size_t one_based;
  int length;
  stl_status pushed;
  if (value == NULL) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                  "SQL parameter is null");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  pushed = vec_push(&query->parameters, &value);
  if (pushed != STL_OK) {
    const orm_status_t status =
        pushed == STL_CAPACITY_EXCEEDED ? ORM_STATUS_LIMIT_EXCEEDED
                                        : ORM_STATUS_OUT_OF_MEMORY;
    orm_error_set(error, status, "append SQL parameter");
    return status;
  }
  one_based = vec_size(&query->parameters);
  length = snprintf(placeholder, sizeof(placeholder),
                    dialect == ORM_SQL_POSTGRES ? "$%zu" : "?%zu",
                    one_based);
  if (length <= 0 || (size_t)length >= sizeof(placeholder)) {
    orm_error_set(error, ORM_STATUS_INTERNAL_ERROR,
                  "format SQL placeholder failed");
    return ORM_STATUS_INTERNAL_ERROR;
  }
  return orm_sql_append(query, limits, placeholder, (size_t)length, error);
}

static const char *orm_sql_comparison(orm_compare_t comparison) {
  switch (comparison) {
    case ORM_COMPARE_EQUAL: return " = ";
    case ORM_COMPARE_NOT_EQUAL: return " != ";
    case ORM_COMPARE_LESS: return " < ";
    case ORM_COMPARE_LESS_EQUAL: return " <= ";
    case ORM_COMPARE_GREATER: return " > ";
    case ORM_COMPARE_GREATER_EQUAL: return " >= ";
    case ORM_COMPARE_LIKE: return " like ";
    case ORM_COMPARE_NOT_LIKE: return " not like ";
    default: return NULL;
  }
}

static orm_status_t orm_sql_expression(orm_sql_query *query, const orm_limits *limits,
    orm_sql_dialect dialect, orm_aggregate_t function, tstr column, orm_error_t *error) {
  const char *prefix;
  switch (function) {
    case ORM_AGG_NONE: return orm_sql_append_tstr(query, limits, column, error);
    case ORM_AGG_COUNT_ALL: return orm_sql_append_cstr(query, limits, "count(*)", error);
    case ORM_AGG_COUNT: prefix = "count("; break;
    case ORM_AGG_COUNT_DISTINCT: prefix = "count(distinct "; break;
    case ORM_AGG_SUM_INT64:
    case ORM_AGG_SUM_DOUBLE: prefix = "sum("; break;
    case ORM_AGG_AVG: prefix = "avg("; break;
    case ORM_AGG_MIN_INT64:
    case ORM_AGG_MIN_DOUBLE: prefix = "min("; break;
    case ORM_AGG_MAX_INT64:
    case ORM_AGG_MAX_DOUBLE: prefix = "max("; break;
    default:
      orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "unknown aggregate");
      return ORM_STATUS_INVALID_ARGUMENT;
  }
  /* PostgreSQL counts already return bigint. Normalize the other result
   * types after aggregation without changing the values being compared. */
  const bool cast_result = dialect == ORM_SQL_POSTGRES &&
      function != ORM_AGG_COUNT && function != ORM_AGG_COUNT_DISTINCT;
  const char *suffix = cast_result
      ? (orm_aggregate_floating(function) ? ") as double precision)" : ") as bigint)")
      : ")";
  orm_status_t status = ORM_STATUS_OK;
  if (cast_result) status = orm_sql_append_cstr(query, limits, "cast(", error);
  if (status == ORM_STATUS_OK) status = orm_sql_append_cstr(query, limits, prefix, error);
  if (status == ORM_STATUS_OK) status = orm_sql_append_tstr(query, limits, column, error);
  if (status == ORM_STATUS_OK) status = orm_sql_append_cstr(query, limits, suffix, error);
  return status;
}

static orm_status_t orm_sql_render_predicates(
    const vec_t *terms, const char *clause, const orm_limits *limits,
    orm_sql_dialect dialect, orm_sql_query *query, orm_error_t *error) {
  size_t index;
  orm_status_t status;
  if (vec_size(terms) == 0u)
    return ORM_STATUS_OK;
  status = orm_sql_append_cstr(query, limits, clause, error);
  if (status != ORM_STATUS_OK)
    return status;
  for (index = 0u; index < vec_size(terms); ++index) {
    const orm_predicate *predicate = vec_at_const(terms, index);
    const char *comparison;
    if (predicate == NULL) {
      orm_error_set(error, ORM_STATUS_INTERNAL_ERROR,
                    "ORM predicate storage is invalid");
      return ORM_STATUS_INTERNAL_ERROR;
    }
    if (index != 0u) {
      status = orm_sql_append_cstr(query, limits, predicate->group.join_or ? " or " : " and ", error);
      if (status != ORM_STATUS_OK)
        return status;
    }
    for (uint32_t i = 0; i < predicate->group.opens; ++i) {
      status = orm_sql_append_cstr(query, limits, "(", error);
      if (status != ORM_STATUS_OK) return status;
    }
    status = orm_sql_expression(query, limits, dialect, predicate->function, predicate->column, error);
    if (status != ORM_STATUS_OK)
      return status;
    if (predicate->value.kind == ORM_VALUE_NULL) {
      if (predicate->comparison == ORM_COMPARE_EQUAL)
        comparison = " is null";
      else if (predicate->comparison == ORM_COMPARE_NOT_EQUAL)
        comparison = " is not null";
      else {
        orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                      "only equality comparisons accept a null value");
        return ORM_STATUS_INVALID_ARGUMENT;
      }
      status = orm_sql_append_cstr(query, limits, comparison, error);
    } else {
      comparison = orm_sql_comparison(predicate->comparison);
      if (comparison == NULL) {
        orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                      "unknown SQL comparison");
        return ORM_STATUS_INVALID_ARGUMENT;
      }
      status = orm_sql_append_cstr(query, limits, comparison, error);
      if (status == ORM_STATUS_OK)
        status = orm_sql_push_parameter(query, limits, dialect,
                                        &predicate->value, error);
    }
    for (uint32_t i = 0; status == ORM_STATUS_OK && i < predicate->group.closes; ++i)
      status = orm_sql_append_cstr(query, limits, ")", error);
    if (status != ORM_STATUS_OK)
      return status;
  }
  return ORM_STATUS_OK;
}

static orm_status_t orm_sql_render_select(const orm_query_plan *plan,
                                          const orm_limits *limits,
                                          orm_sql_dialect dialect,
                                          orm_sql_query *query,
                                          orm_error_t *error) {
  size_t index;
  orm_status_t status;
  if (!plan->select_all && vec_size(&plan->columns) == 0u) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "SELECT query has no projected columns");
    return ORM_STATUS_INVALID_STATE;
  }
  if (!orm_distinct_valid(plan)) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "DISTINCT requires projected order columns");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  status = orm_sql_append_cstr(query, limits, plan->distinct ? "select distinct " : "select ", error);
  if (status != ORM_STATUS_OK)
    return status;
  if (plan->select_all) {
    status = orm_sql_append_cstr(query, limits, "*", error);
  } else {
    for (index = 0u; index < vec_size(&plan->columns); ++index) {
      const orm_select_column *column = vec_at_const(&plan->columns, index);
      if (index != 0u) {
        status = orm_sql_append_cstr(query, limits, ", ", error);
        if (status != ORM_STATUS_OK)
          return status;
      }
      status = orm_sql_expression(query, limits, dialect, column->function, column->name, error);
      /* Preserve the DTO member's exact case on PostgreSQL. Aliases are
       * single identifiers, validated at both plan admission boundaries. */
      if (status == ORM_STATUS_OK && column->alias) {
        status = orm_sql_append_cstr(query, limits, " as \"", error);
        if (status == ORM_STATUS_OK)
          status = orm_sql_append_tstr(query, limits, column->alias, error);
        if (status == ORM_STATUS_OK)
          status = orm_sql_append_cstr(query, limits, "\"", error);
      }
      if (status != ORM_STATUS_OK)
        return status;
    }
  }
  if (status == ORM_STATUS_OK)
    status = orm_sql_append_cstr(query, limits, " from ", error);
  if (status == ORM_STATUS_OK)
    status = orm_sql_append_tstr(query, limits, plan->table, error);
  for (index = 0; status == ORM_STATUS_OK && index < vec_size(&plan->joins); ++index) {
    const orm_join *join = vec_at_const(&plan->joins, index);
    status = orm_sql_append_cstr(query, limits,
        join->kind == ORM_JOIN_LEFT ? " left join " : " inner join ", error);
    if (status == ORM_STATUS_OK) status = orm_sql_append_tstr(query, limits, join->table, error);
    if (status == ORM_STATUS_OK) status = orm_sql_append_cstr(query, limits, " on ", error);
    if (status == ORM_STATUS_OK) status = orm_sql_append_tstr(query, limits, join->left, error);
    if (status == ORM_STATUS_OK) status = orm_sql_append_cstr(query, limits, " = ", error);
    if (status == ORM_STATUS_OK) status = orm_sql_append_tstr(query, limits, join->table, error);
    if (status == ORM_STATUS_OK) status = orm_sql_append_cstr(query, limits, ".", error);
    if (status == ORM_STATUS_OK) status = orm_sql_append_tstr(query, limits, join->right, error);
  }
  if (status == ORM_STATUS_OK)
    status = orm_sql_render_predicates(&plan->predicates, " where ", limits, dialect, query, error);
  for (index = 0; status == ORM_STATUS_OK && index < vec_size(&plan->group_by); ++index) {
    const tstr *key = vec_at_const(&plan->group_by, index);
    status = orm_sql_append_cstr(query, limits, index ? ", " : " group by ", error);
    if (status == ORM_STATUS_OK) status = orm_sql_append_tstr(query, limits, *key, error);
  }
  if (status == ORM_STATUS_OK)
    status = orm_sql_render_predicates(&plan->having, " having ", limits, dialect, query, error);
  for (index = 0; status == ORM_STATUS_OK && index < vec_size(&plan->order_by); ++index) {
    const orm_ordering *key = vec_at_const(&plan->order_by, index);
    status = orm_sql_append_cstr(query, limits, index ? ", " : " order by ", error);
    if (status == ORM_STATUS_OK)
      status = orm_sql_append_tstr(query, limits, key->column, error);
    if (status == ORM_STATUS_OK)
      status = orm_sql_append_cstr(
          query, limits,
          key->order == ORM_ORDER_DESCENDING ? " desc" : " asc",
          error);
  }
  if (status == ORM_STATUS_OK && plan->has_limit) {
    status = orm_sql_append_cstr(query, limits, " limit ", error);
    if (status == ORM_STATUS_OK)
      status = orm_sql_append_u64(query, limits, plan->limit, error);
  } else if (status == ORM_STATUS_OK && plan->has_offset &&
             dialect == ORM_SQL_SQLITE) {
    status = orm_sql_append_cstr(query, limits, " limit -1", error);
  }
  if (status == ORM_STATUS_OK && plan->has_offset) {
    status = orm_sql_append_cstr(query, limits, " offset ", error);
    if (status == ORM_STATUS_OK)
      status = orm_sql_append_u64(query, limits, plan->offset, error);
  }
  return status;
}

static orm_status_t orm_sql_render_insert(const orm_query_plan *plan,
                                          const orm_limits *limits,
                                          orm_sql_dialect dialect,
                                          orm_sql_query *query,
                                          orm_error_t *error) {
  size_t index;
  orm_status_t status;
  if (vec_size(&plan->assignments) == 0u) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "INSERT query has no assignments");
    return ORM_STATUS_INVALID_STATE;
  }
  status = orm_sql_append_cstr(query, limits, "insert into ", error);
  if (status == ORM_STATUS_OK)
    status = orm_sql_append_tstr(query, limits, plan->table, error);
  if (status == ORM_STATUS_OK)
    status = orm_sql_append_cstr(query, limits, " (", error);
  for (index = 0u; status == ORM_STATUS_OK &&
                   index < vec_size(&plan->assignments); ++index) {
    const orm_assignment *assignment =
        (const orm_assignment *)vec_at_const(&plan->assignments, index);
    if (index != 0u)
      status = orm_sql_append_cstr(query, limits, ", ", error);
    if (status == ORM_STATUS_OK)
      status = orm_sql_append_tstr(query, limits, assignment->column, error);
  }
  if (status == ORM_STATUS_OK)
    status = orm_sql_append_cstr(query, limits, ") values (", error);
  for (index = 0u; status == ORM_STATUS_OK &&
                   index < vec_size(&plan->assignments); ++index) {
    const orm_assignment *assignment =
        (const orm_assignment *)vec_at_const(&plan->assignments, index);
    if (index != 0u)
      status = orm_sql_append_cstr(query, limits, ", ", error);
    if (status != ORM_STATUS_OK)
      break;
    status = assignment->value.kind == ORM_VALUE_NULL
                 ? orm_sql_append_cstr(query, limits, "null", error)
                 : orm_sql_push_parameter(query, limits, dialect,
                                          &assignment->value, error);
  }
  if (status == ORM_STATUS_OK)
    status = orm_sql_append_cstr(query, limits, ")", error);
  return status;
}

static orm_status_t orm_sql_render_update(const orm_query_plan *plan,
                                          const orm_limits *limits,
                                          orm_sql_dialect dialect,
                                          orm_sql_query *query,
                                          orm_error_t *error) {
  size_t index;
  orm_status_t status;
  if (vec_size(&plan->assignments) == 0u) {
    orm_error_set(error, ORM_STATUS_INVALID_STATE,
                  "UPDATE query has no assignments");
    return ORM_STATUS_INVALID_STATE;
  }
  status = orm_sql_append_cstr(query, limits, "update ", error);
  if (status == ORM_STATUS_OK)
    status = orm_sql_append_tstr(query, limits, plan->table, error);
  if (status == ORM_STATUS_OK)
    status = orm_sql_append_cstr(query, limits, " set ", error);
  for (index = 0u; status == ORM_STATUS_OK &&
                   index < vec_size(&plan->assignments); ++index) {
    const orm_assignment *assignment =
        (const orm_assignment *)vec_at_const(&plan->assignments, index);
    if (index != 0u)
      status = orm_sql_append_cstr(query, limits, ", ", error);
    if (status == ORM_STATUS_OK)
      status = orm_sql_append_tstr(query, limits, assignment->column, error);
    if (status == ORM_STATUS_OK)
      status = orm_sql_append_cstr(query, limits, " = ", error);
    if (status == ORM_STATUS_OK && assignment->operation != ORM_ASSIGN_SET) {
      const char *op = orm_adjustment_operator(assignment->operation);
      if (!op) {
        orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT, "invalid UPDATE operation");
        return ORM_STATUS_INVALID_ARGUMENT;
      }
      status = orm_sql_append_tstr(query, limits, assignment->column, error);
      if (status == ORM_STATUS_OK)
        status = orm_sql_append_cstr(query, limits, op, error);
    }
    if (status == ORM_STATUS_OK)
      status = assignment->value.kind == ORM_VALUE_NULL
                   ? orm_sql_append_cstr(query, limits, "null", error)
                   : orm_sql_push_parameter(query, limits, dialect,
                                            &assignment->value, error);
  }
  if (status == ORM_STATUS_OK)
    status = orm_sql_render_predicates(&plan->predicates, " where ", limits, dialect, query, error);
  return status;
}

static orm_status_t orm_sql_render_delete(const orm_query_plan *plan,
                                          const orm_limits *limits,
                                          orm_sql_dialect dialect,
                                          orm_sql_query *query,
                                          orm_error_t *error) {
  orm_status_t status = orm_sql_append_cstr(query, limits, "delete from ",
                                             error);
  if (status == ORM_STATUS_OK)
    status = orm_sql_append_tstr(query, limits, plan->table, error);
  if (status == ORM_STATUS_OK)
    status = orm_sql_render_predicates(&plan->predicates, " where ", limits, dialect, query, error);
  return status;
}

typedef enum orm_sql_scan_state {
  ORM_SQL_SCAN_NORMAL = 0,
  ORM_SQL_SCAN_SINGLE_QUOTE,
  ORM_SQL_SCAN_DOUBLE_QUOTE,
  ORM_SQL_SCAN_LINE_COMMENT,
  ORM_SQL_SCAN_BLOCK_COMMENT,
  ORM_SQL_SCAN_DOLLAR_QUOTE
} orm_sql_scan_state;

static size_t orm_sql_dollar_delimiter(const char *sql, size_t size,
                                       size_t offset) {
  size_t index;
  if (offset >= size || sql[offset] != '$')
    return 0u;
  for (index = offset + 1u; index < size; ++index) {
    const unsigned char next = (unsigned char)sql[index];
    if (next == '$')
      return index - offset + 1u;
    if (!((next >= (unsigned char)'a' && next <= (unsigned char)'z') ||
          (next >= (unsigned char)'A' && next <= (unsigned char)'Z') ||
          next == (unsigned char)'_' ||
          (index != offset + 1u && next >= (unsigned char)'0' &&
           next <= (unsigned char)'9')))
      return 0u;
  }
  return 0u;
}

static int orm_sql_identifier_character(unsigned char value) {
  return (value >= (unsigned char)'a' && value <= (unsigned char)'z') ||
         (value >= (unsigned char)'A' && value <= (unsigned char)'Z') ||
         (value >= (unsigned char)'0' && value <= (unsigned char)'9') ||
         value == (unsigned char)'_' || value == (unsigned char)'$';
}

static int orm_sql_escape_string_prefix(const char *sql, size_t offset) {
  const unsigned char prefix =
      offset != 0u ? (unsigned char)sql[offset - 1u] : 0u;
  return (prefix == (unsigned char)'e' || prefix == (unsigned char)'E') &&
         (offset == 1u ||
          !orm_sql_identifier_character((unsigned char)sql[offset - 2u]));
}

static void orm_sql_normalize_raw_placeholders(tstr sql,
                                                orm_sql_dialect dialect) {
  orm_sql_scan_state state = ORM_SQL_SCAN_NORMAL;
  int single_backslash_escapes = 0;
  size_t block_depth = 0u;
  size_t dollar_offset = 0u;
  size_t dollar_size = 0u;
  size_t index;
  const size_t size = tstr_len(sql);
  if (sql == NULL || dialect != ORM_SQL_POSTGRES)
    return;
  for (index = 0u; index < size; ++index) {
    const char next = sql[index];
    const char after = index + 1u < size ? sql[index + 1u] : '\0';
    switch (state) {
      case ORM_SQL_SCAN_NORMAL:
        if (next == '\'') {
          single_backslash_escapes = orm_sql_escape_string_prefix(sql, index);
          state = ORM_SQL_SCAN_SINGLE_QUOTE;
        } else if (next == '"')
          state = ORM_SQL_SCAN_DOUBLE_QUOTE;
        else if (next == '-' && after == '-') {
          state = ORM_SQL_SCAN_LINE_COMMENT;
          ++index;
        } else if (next == '/' && after == '*') {
          state = ORM_SQL_SCAN_BLOCK_COMMENT;
          block_depth = 1u;
          ++index;
        } else if (next == '$' &&
                   (dollar_size = orm_sql_dollar_delimiter(sql, size, index)) != 0u) {
          state = ORM_SQL_SCAN_DOLLAR_QUOTE;
          dollar_offset = index;
          index += dollar_size - 1u;
        } else if (next == '?' && after >= '1' && after <= '9') {
          sql[index] = '$';
        }
        break;
      case ORM_SQL_SCAN_SINGLE_QUOTE:
        if (single_backslash_escapes && next == '\\' && after != '\0')
          ++index;
        else if (next == '\'' && after == '\'')
          ++index;
        else if (next == '\'') {
          state = ORM_SQL_SCAN_NORMAL;
          single_backslash_escapes = 0;
        }
        break;
      case ORM_SQL_SCAN_DOUBLE_QUOTE:
        if (next == '"' && after == '"')
          ++index;
        else if (next == '"')
          state = ORM_SQL_SCAN_NORMAL;
        break;
      case ORM_SQL_SCAN_LINE_COMMENT:
        if (next == '\n' || next == '\r')
          state = ORM_SQL_SCAN_NORMAL;
        break;
      case ORM_SQL_SCAN_BLOCK_COMMENT:
        if (next == '/' && after == '*') {
          ++block_depth;
          ++index;
        } else if (next == '*' && after == '/') {
          --block_depth;
          ++index;
          if (block_depth == 0u)
            state = ORM_SQL_SCAN_NORMAL;
        }
        break;
      case ORM_SQL_SCAN_DOLLAR_QUOTE:
        if (next == '$' && index + dollar_size <= size &&
            memcmp(sql + index, sql + dollar_offset, dollar_size) == 0) {
          index += dollar_size - 1u;
          state = ORM_SQL_SCAN_NORMAL;
        }
        break;
      default: return;
    }
  }
}

static orm_status_t orm_sql_render_raw(const orm_query_plan *plan,
                                       const orm_limits *limits,
                                       orm_sql_dialect dialect,
                                       orm_sql_query *query,
                                       orm_error_t *error) {
  size_t index;
  orm_status_t status = orm_sql_append_tstr(query, limits, plan->raw_sql,
                                             error);
  if (status == ORM_STATUS_OK)
    orm_sql_normalize_raw_placeholders(query->text, dialect);
  for (index = 0u; status == ORM_STATUS_OK &&
                   index < vec_size(&plan->raw_parameters); ++index) {
    const orm_owned_value *value = (const orm_owned_value *)
        vec_at_const(&plan->raw_parameters, index);
    const stl_status pushed = vec_push(&query->parameters, &value);
    if (pushed != STL_OK) {
      status = pushed == STL_CAPACITY_EXCEEDED ? ORM_STATUS_LIMIT_EXCEEDED
                                               : ORM_STATUS_OUT_OF_MEMORY;
      orm_error_set(error, status, "append raw SQL parameter");
    }
  }
  return status;
}

orm_status_t orm_sql_render(const orm_query_plan *plan,
                            const orm_limits *limits,
                            orm_sql_dialect dialect,
                            orm_sql_query *out_query,
                            orm_error_t *error) {
  orm_status_t status;
  if (plan == NULL || limits == NULL || out_query == NULL ||
      (dialect != ORM_SQL_SQLITE && dialect != ORM_SQL_POSTGRES)) {
    orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                  "invalid SQL render request");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  memset(out_query, 0, sizeof(*out_query));
  /* SQLite and PostgreSQL both require signed 64-bit pagination values.
   * Keep the unsigned driver plan intact for the separate MySQL renderer. */
  if (plan->kind == ORM_QUERY_SELECT &&
      ((plan->has_limit && plan->limit > INT64_MAX) ||
       (plan->has_offset && plan->offset > INT64_MAX))) {
    orm_error_set(error, ORM_STATUS_OUT_OF_RANGE,
                  "LIMIT or OFFSET exceeds the signed 64-bit range");
    return ORM_STATUS_OUT_OF_RANGE;
  }
  if (vec_init_bytes(&out_query->parameters,
                     sizeof(const orm_owned_value *),
                     _Alignof(const orm_owned_value *),
                     limits->max_parameters) != STL_OK) {
    orm_error_set(error, ORM_STATUS_OUT_OF_MEMORY,
                  "initialize SQL parameter view");
    return ORM_STATUS_OUT_OF_MEMORY;
  }
  out_query->text = tstr_new();
  if (out_query->text == NULL) {
    orm_sql_query_destroy(out_query);
    orm_error_set(error, ORM_STATUS_OUT_OF_MEMORY,
                  "initialize rendered SQL text");
    return ORM_STATUS_OUT_OF_MEMORY;
  }
  switch (plan->kind) {
    case ORM_QUERY_SELECT:
      status = orm_sql_render_select(plan, limits, dialect, out_query, error);
      break;
    case ORM_QUERY_INSERT:
      status = orm_sql_render_insert(plan, limits, dialect, out_query, error);
      break;
    case ORM_QUERY_UPDATE:
      status = orm_sql_render_update(plan, limits, dialect, out_query, error);
      break;
    case ORM_QUERY_DELETE:
      status = orm_sql_render_delete(plan, limits, dialect, out_query, error);
      break;
    case ORM_QUERY_RAW:
      status = orm_sql_render_raw(plan, limits, dialect, out_query, error);
      break;
    default:
      orm_error_set(error, ORM_STATUS_INVALID_ARGUMENT,
                    "unknown ORM query kind");
      status = ORM_STATUS_INVALID_ARGUMENT;
      break;
  }
  if (status != ORM_STATUS_OK) {
    orm_sql_query_destroy(out_query);
    return status;
  }
  orm_error_set(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

void orm_sql_query_destroy(orm_sql_query *query) {
  if (query == NULL)
    return;
  tstr_freep(&query->text);
  vec_destroy(&query->parameters);
  memset(query, 0, sizeof(*query));
}
