#ifndef ORM_INTERNAL_H
#define ORM_INTERNAL_H

#include "orm_row_publisher.h"

#include <orm.h>
#include <orm_driver_base.h>
#include <cstl.h>

#include <float.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(ORM_NATIVE_OWNER_CANDIDATE)
#include "orm_owner.h"
#endif

enum {
  ORM_BACKEND_OPS_ABI_VERSION = 1u,
  ORM_TRANSACTION_BACKEND_OPS_ABI_VERSION = 1u
};

typedef enum orm_query_kind {
  ORM_QUERY_SELECT = 0,
  ORM_QUERY_INSERT,
  ORM_QUERY_UPDATE,
  ORM_QUERY_DELETE,
  ORM_QUERY_RAW
} orm_query_kind;

typedef struct orm_limits {
  size_t max_parameters;
  size_t max_columns;
  size_t max_predicates;
  size_t max_assignments;
  size_t max_query_bytes;
  size_t max_parameter_bytes;
  uint64_t max_result_rows;
  uint64_t max_result_bytes;
} orm_limits;

typedef struct orm_owned_value {
  orm_value_kind_t kind;
  union {
    int64_t int64_value;
    uint64_t uint64_value;
    double double_value;
    uint8_t boolean_value;
  } data;
  tstr bytes;
} orm_owned_value;

typedef struct orm_assignment {
  tstr column;
  orm_owned_value value;
  orm_assignment_op_t operation;
} orm_assignment;

typedef struct orm_predicate {
  tstr column;
  orm_compare_t comparison;
  orm_owned_value value;
  orm_predicate_group_t group;
  orm_aggregate_t function;
} orm_predicate;

/* Shared by plan admission and driver materialization. A binary expression
 * with n leaves needs at most n - 1 pairs, bounding nesting and render work. */
typedef struct orm_group_state {
  size_t depth;
  size_t pairs;
} orm_group_state;

static inline bool orm_group_advance(orm_group_state *state,
                                     orm_predicate_group_t group,
                                     size_t index, size_t count) {
  if (group.join_or > 1u || (group.join_or && state->depth == 0u) ||
      state->pairs >= count || group.opens >= count - state->pairs)
    return false;
  state->pairs += group.opens;
  state->depth += group.opens;
  if (group.closes > state->depth)
    return false;
  state->depth -= group.closes;
  return index + 1u != count || state->depth == 0u;
}

typedef struct orm_ordering {
  tstr column;
  orm_order_t order;
} orm_ordering;

typedef struct orm_select_column {
  tstr name;
  tstr alias;
  orm_aggregate_t function;
} orm_select_column;

typedef struct orm_join {
  orm_join_kind_t kind;
  tstr table;
  tstr left;
  tstr right;
} orm_join;

typedef struct orm_query_plan {
  orm_query_kind kind;
  tstr table;
  tstr raw_sql;
  vec_t columns;
  vec_t joins;
  vec_t group_by;
  vec_t having;
  vec_t assignments;
  vec_t predicates;
  vec_t raw_parameters;
  vec_t order_by;
  uint64_t limit;
  uint64_t offset;
  size_t parameter_bytes;
  bool select_all;
  bool distinct;
  bool has_limit;
  bool has_offset;
  bool has_groups;
  bool has_adjustments;
} orm_query_plan;

static inline bool orm_plan_aliased(const orm_query_plan *plan) {
  if (!vec_size(&plan->columns)) return false;
  const orm_select_column *first = vec_at_const(&plan->columns, 0u);
  return first->alias != NULL;
}

static inline bool orm_plan_aggregated(const orm_query_plan *plan) {
  if (vec_size(&plan->group_by) || vec_size(&plan->having)) return true;
  if (!orm_plan_aliased(plan)) return false;
  /* Without grouping keys an admitted list is either all ordinary columns
   * or all aggregates. orm_aggregate_valid rejects mixed lists. */
  const orm_select_column *first = vec_at_const(&plan->columns, 0u);
  return first->function != ORM_AGG_NONE;
}

static inline void orm_aggregate_clear(orm_query_plan *plan) {
  for (size_t i = 0; i < vec_size(&plan->group_by); ++i)
    tstr_freep((tstr *)vec_at(&plan->group_by, i));
  (void)vec_clear(&plan->group_by);
  for (size_t i = 0; i < vec_size(&plan->having); ++i) {
    orm_predicate *term = vec_at(&plan->having, i);
    tstr_freep(&term->column);
    tstr_freep(&term->value.bytes);
  }
  (void)vec_clear(&plan->having);
}

static inline void orm_columns_clear(orm_query_plan *plan) {
  for (size_t i = 0; i < vec_size(&plan->columns); ++i) {
    orm_select_column *item = vec_at(&plan->columns, i);
    tstr_freep(&item->name);
    tstr_freep(&item->alias);
  }
  (void)vec_clear(&plan->columns);
}

static inline void orm_join_destroy(orm_join *item) {
  tstr_freep(&item->table);
  tstr_freep(&item->left);
  tstr_freep(&item->right);
}

static inline void orm_select_storage_destroy(orm_query_plan *plan) {
  for (size_t i = 0; i < vec_size(&plan->order_by); ++i) {
    orm_ordering *key = vec_at(&plan->order_by, i);
    tstr_freep(&key->column);
  }
  vec_destroy(&plan->order_by);
  orm_aggregate_clear(plan);
  vec_destroy(&plan->group_by);
  vec_destroy(&plan->having);
  orm_columns_clear(plan);
  vec_destroy(&plan->columns);
  for (size_t i = 0; i < vec_size(&plan->joins); ++i)
    orm_join_destroy(vec_at(&plan->joins, i));
  vec_destroy(&plan->joins);
}

static inline bool orm_identifier_equal(vstr a, vstr b) {
  if (a.len != b.len) return false;
  for (size_t i = 0; i < a.len; ++i) {
    char x = a.data[i], y = b.data[i];
    if (x >= 'A' && x <= 'Z') x = (char)(x + ('a' - 'A'));
    if (y >= 'A' && y <= 'Z') y = (char)(y + ('a' - 'A'));
    if (x != y) return false;
  }
  return true;
}

static inline bool orm_assignment_exists(const orm_query_plan *plan, vstr name) {
  for (size_t i = 0; i < vec_size(&plan->assignments); ++i) {
    const orm_assignment *entry = vec_at_const(&plan->assignments, i);
    if (orm_identifier_equal(tstr_to_v(entry->column), name)) return true;
  }
  return false;
}

static inline const char *orm_adjustment_operator(orm_assignment_op_t operation) {
  switch (operation) {
    case ORM_ASSIGN_ADD: return " + ";
    case ORM_ASSIGN_SUBTRACT: return " - ";
    default: return NULL;
  }
}

static inline orm_status_t orm_adjustment_kind(orm_assignment_op_t operation,
                                               orm_value_kind_t kind) {
  if (!orm_adjustment_operator(operation)) return ORM_STATUS_INVALID_ARGUMENT;
  if (kind == ORM_VALUE_NULL) return ORM_STATUS_NULL_VALUE;
  return kind == ORM_VALUE_INT64 || kind == ORM_VALUE_UINT64 || kind == ORM_VALUE_DOUBLE
      ? ORM_STATUS_OK : ORM_STATUS_TYPE_ERROR;
}

static inline bool orm_amount_positive(const orm_owned_value *value) {
  switch (value->kind) {
    case ORM_VALUE_INT64: return value->data.int64_value > 0;
    case ORM_VALUE_UINT64: return value->data.uint64_value > 0;
    case ORM_VALUE_DOUBLE:
      return value->data.double_value > 0 && value->data.double_value <= DBL_MAX;
    default: return false;
  }
}

static inline bool orm_alias_available(const orm_query_plan *plan, vstr name) {
  for (size_t i = 0; i < vec_size(&plan->columns); ++i) {
    const orm_select_column *column = vec_at_const(&plan->columns, i);
    if (orm_identifier_equal(tstr_to_v(column->alias), name)) return false;
  }
  return true;
}

static inline bool orm_has_group_key(const orm_query_plan *plan, vstr name) {
  for (size_t i = 0; i < vec_size(&plan->group_by); ++i) {
    const tstr *key = vec_at_const(&plan->group_by, i);
    if (orm_identifier_equal(tstr_to_v(*key), name)) return true;
  }
  return false;
}

static inline bool orm_has_order_key(const orm_query_plan *plan, vstr name) {
  for (size_t i = 0; i < vec_size(&plan->order_by); ++i) {
    const orm_ordering *key = vec_at_const(&plan->order_by, i);
    if (orm_identifier_equal(tstr_to_v(key->column), name)) return true;
  }
  return false;
}

/* Compare physical names, including qualifiers. A DTO alias or a column
 * inside an aggregate does not project the source column itself. */
static inline bool orm_projects_key(const orm_query_plan *plan, vstr name) {
  for (size_t i = 0; i < vec_size(&plan->columns); ++i) {
    const orm_select_column *item = vec_at_const(&plan->columns, i);
    if (item->function == ORM_AGG_NONE &&
        orm_identifier_equal(tstr_to_v(item->name), name)) return true;
  }
  return false;
}

static inline bool orm_order_keys_projected(const orm_query_plan *plan) {
  for (size_t i = 0; i < vec_size(&plan->order_by); ++i) {
    const orm_ordering *key = vec_at_const(&plan->order_by, i);
    if (!orm_projects_key(plan, tstr_to_v(key->column))) return false;
  }
  return true;
}

static inline bool orm_distinct_valid(const orm_query_plan *plan) {
  return !plan->distinct || plan->select_all || orm_order_keys_projected(plan);
}

static inline bool orm_aggregate_known(orm_aggregate_t function) {
  return function >= ORM_AGG_COUNT_ALL && function <= ORM_AGG_MAX_DOUBLE;
}

static inline bool orm_aggregate_floating(orm_aggregate_t function) {
  return function == ORM_AGG_AVG || function == ORM_AGG_SUM_DOUBLE ||
         function == ORM_AGG_MIN_DOUBLE || function == ORM_AGG_MAX_DOUBLE;
}

static inline bool orm_expression_valid(orm_aggregate_t function, uint64_t column_bytes) {
  return (function == ORM_AGG_NONE || orm_aggregate_known(function)) &&
         (function == ORM_AGG_COUNT_ALL) == (column_bytes == 0u);
}

static inline bool orm_having_valid(orm_aggregate_t function, orm_compare_t comparison,
                                    orm_value_kind_t kind) {
  if (!orm_aggregate_known(function) ||
      comparison < ORM_COMPARE_EQUAL || comparison > ORM_COMPARE_GREATER_EQUAL)
    return false;
  return kind == ORM_VALUE_INT64 ||
      (kind == ORM_VALUE_DOUBLE && orm_aggregate_floating(function));
}

/* Even engines accepting arbitrary ungrouped columns must not choose a
 * different source row for a DTO field. Enforce the same rule in plugins. */
static inline bool orm_aggregate_valid(const orm_query_plan *plan) {
  if (!orm_plan_aliased(plan)) return false;
  bool has_aggregate = false;
  for (size_t i = 0; i < vec_size(&plan->columns); ++i) {
    const orm_select_column *item = vec_at_const(&plan->columns, i);
    if (item->function == ORM_AGG_NONE) {
      if (!orm_has_group_key(plan, tstr_to_v(item->name))) return false;
    } else has_aggregate = true;
  }
  if (!has_aggregate && !vec_size(&plan->group_by)) return false;
  for (size_t i = 0; i < vec_size(&plan->order_by); ++i) {
    const orm_ordering *key = vec_at_const(&plan->order_by, i);
    if (!orm_has_group_key(plan, tstr_to_v(key->column))) return false;
  }
  return true;
}

/* The host and the driver both check the same ordered join chain. A new
 * table may reference only the root or a table already present in the plan. */
static inline bool orm_join_valid(const orm_query_plan *plan, const orm_join *item) {
  if (item->kind != ORM_JOIN_INNER && item->kind != ORM_JOIN_LEFT) return false;
  const char *dot = strrchr(item->left, '.');
  if (!dot) return false;
  const vstr prefix = {item->left, (size_t)(dot - item->left)};
  const vstr table = tstr_to_v(item->table);
  bool anchored = orm_identifier_equal(prefix, tstr_to_v(plan->table));
  if (orm_identifier_equal(table, tstr_to_v(plan->table))) return false;
  for (size_t i = 0; i < vec_size(&plan->joins); ++i) {
    const orm_join *prior = vec_at_const(&plan->joins, i);
    if (orm_identifier_equal(table, tstr_to_v(prior->table))) return false;
    if (orm_identifier_equal(prefix, tstr_to_v(prior->table))) anchored = true;
  }
  return anchored;
}

typedef struct orm_backend orm_backend;
typedef struct orm_transaction_backend orm_transaction_backend;

typedef struct orm_transaction_backend_ops {
  size_t struct_size;
  uint32_t abi_version;
  void (*destroy)(void *context);
  orm_status_t (*open_cursor)(void *context, const orm_query_plan *plan,
                              const orm_limits *limits,
                              orm_row_cursor *out_cursor,
                              orm_error_t *error);
  orm_status_t (*execute_command)(void *context, const orm_query_plan *plan,
                                  const orm_limits *limits,
                                  uint64_t *affected_rows,
                                  orm_error_t *error);
  orm_status_t (*commit)(void *context, orm_error_t *error);
  orm_status_t (*rollback)(void *context, orm_error_t *error);
  orm_status_t (*savepoint)(void *context, vstr name, orm_error_t *error);
  orm_status_t (*rollback_to_savepoint)(void *context, vstr name,
                                        orm_error_t *error);
  orm_status_t (*release_savepoint)(void *context, vstr name,
                                    orm_error_t *error);
} orm_transaction_backend_ops;

struct orm_transaction_backend {
  const orm_transaction_backend_ops *ops;
  void *context;
};

typedef struct orm_backend_ops {
  size_t struct_size;
  uint32_t abi_version;
  void (*destroy)(void *context);
  orm_status_t (*open_cursor)(void *context, const orm_query_plan *plan,
                              const orm_limits *limits,
                              orm_row_cursor *out_cursor,
                              orm_error_t *error);
  orm_status_t (*execute_command)(void *context, const orm_query_plan *plan,
                                  const orm_limits *limits,
                                  uint64_t *affected_rows,
                                  orm_error_t *error);
  orm_status_t (*begin_transaction)(void *context, orm_isolation_t isolation,
                                    orm_transaction_backend *out_transaction,
                                    orm_error_t *error);
  orm_status_t (*open_async_cursor)(void *context, const orm_query_plan *plan,
      const orm_limits *limits, const orm_async_config_t *async_config,
      orm_row_cursor *out_cursor, orm_error_t *error);
} orm_backend_ops;

struct orm_backend {
  const orm_backend_ops *ops;
  void *context;
};

struct orm_connection {
#if defined(ORM_NATIVE_OWNER_CANDIDATE)
  orm_owner owner;
  /* Terminal business failure, protected by owner.mutex; cleanup stays legal. */
  orm_status_t failure;
  /* One native interval, including its deferred cleanup; owner.mutex protects
   * admission and the intrusive FIFO, never a native callback. */
  bool native_active;
  orm_native_cleanup *cleanup_head;
  orm_native_cleanup *cleanup_tail;
  /* An idle cleanup interval transfers existing holds instead of allocating
   * another dependent. Final connection release waits for that interval. */
  orm_owner_action native_final_action;
  orm_owner_cleanup_policy cleanup_policy;
  orm_error_t cleanup_error;
#endif
  orm_limits limits;
  uint32_t driver_id_size;
  char driver_id[ORM_DRIVER_ID_MAX_BYTES + 1u];
  orm_backend backend;
};

struct orm_query {
#if defined(ORM_NATIVE_OWNER_CANDIDATE)
  orm_owner owner;
#endif
  orm_connection_t *connection;
  orm_query_plan plan;
  /* Explicit caller intent for unfiltered writes. The driver only needs the plan. */
  bool all_rows;
};

typedef enum orm_transaction_state {
  ORM_TRANSACTION_ACTIVE = 0,
  ORM_TRANSACTION_COMMITTED,
  ORM_TRANSACTION_ROLLED_BACK,
#if defined(ORM_NATIVE_OWNER_CANDIDATE)
  ORM_TRANSACTION_COMMIT_UNKNOWN
#endif
} orm_transaction_state;

struct orm_transaction {
#if defined(ORM_NATIVE_OWNER_CANDIDATE)
  orm_owner owner;
  /* Protected by owner.mutex; native callbacks never hold that mutex. */
  bool operation_active;
  orm_error_t cleanup_error;
  orm_native_cleanup native_cleanup;
#endif
  orm_connection_t *connection;
  orm_transaction_backend backend;
  orm_transaction_state state;
};

typedef orm_status_t (*orm_backend_factory_v1)(
    const orm_config_t *config, const orm_limits *limits,
    orm_backend *out_backend, orm_error_t *error);

typedef orm_status_t (*orm_backend_factory_context_v1)(
    const orm_config_t *config, const orm_limits *limits, void *context,
    orm_backend *out_backend, orm_error_t *error);

bool orm_query_returns_rows(const orm_query_plan *plan);

/* Shared materialization accumulator. Caller owns the query/native interval;
 * borrowed row views are consumed inside one step. */
orm_status_t orm_result_create(const orm_limits *limits,
    orm_result_t **out_result, orm_error_t *error);
orm_status_t orm_result_step(orm_result_t *result, const orm_limits *limits,
    orm_row_cursor *cursor, orm_row_cursor_step *out_step, orm_error_t *error);

/* Core-only synchronous materialization. Caller holds query/transaction leases
 * and the connection native interval through cursor disposal and decoding. */
orm_status_t orm_result_execute_native(orm_query_t *query, orm_backend *database,
    orm_transaction_backend *transaction, orm_result_t **out_result, orm_error_t *error);

ORM_C_API void orm_error_set(orm_error_t *error, orm_status_t status,
                             const char *message);
ORM_C_API bool orm_view_valid(vstr value, bool allow_empty);
ORM_C_API bool orm_view_equal_cstr(vstr value, const char *text);
const orm_option_t *orm_option_find(const orm_config_t *config,
                                    const char *keyword);
ORM_C_API orm_status_t ORM_C_CALL orm_connect_with_factory_v1(
    const orm_config_t *config, orm_backend_factory_v1 factory,
    orm_connection_t **out_connection, orm_error_t *error);
orm_status_t orm_connect_with_factory_context_v1(
    const orm_config_t *config, orm_backend_factory_context_v1 factory,
    void *factory_context, orm_connection_t **out_connection,
    orm_error_t *error);

/* Driver host lifetime bridge: parent is the exact frozen query plan token
 * supplied through orm_driver_plan_view_v1.context. These helpers acquire and
 * release the same #28 query dependent lease; they do not create a registry. */
orm_status_t orm_query_acquire_driver_lease(
    const orm_query_plan *plan, void **out_lease, orm_error_t *error);
void orm_query_release_driver_lease(void *lease);

orm_status_t orm_plan_init(orm_query_plan *plan, orm_query_kind kind,
                           vstr input, const orm_limits *limits,
                           orm_error_t *error);
void orm_plan_destroy(orm_query_plan *plan);
orm_status_t orm_plan_select_all(orm_query_plan *plan, orm_error_t *error);
orm_status_t orm_plan_add_column(orm_query_plan *plan, vstr column,
                                 const orm_limits *limits,
                                 orm_error_t *error);
orm_status_t orm_plan_project(orm_query_plan *plan, const orm_projection_t *columns,
                              uint32_t count, const orm_limits *limits, orm_error_t *error);
orm_status_t orm_plan_project_aggregates(orm_query_plan *plan, const orm_projection_t *columns,
    const orm_aggregate_t *functions, uint32_t count, const orm_limits *limits, orm_error_t *error);
orm_status_t orm_plan_group_by(orm_query_plan *plan, vstr column,
                               const orm_limits *limits, orm_error_t *error);
orm_status_t orm_plan_having(orm_query_plan *plan, orm_aggregate_t function, vstr column,
    orm_compare_t comparison, orm_value_t value, const orm_limits *limits, orm_error_t *error);
orm_status_t orm_plan_join(orm_query_plan *plan, orm_join_kind_t kind, vstr table,
                           vstr left, vstr right, const orm_limits *limits, orm_error_t *error);
orm_status_t orm_plan_add_assignment(orm_query_plan *plan, vstr column,
                                     orm_value_t value,
                                     const orm_limits *limits,
                                     orm_error_t *error);
orm_status_t orm_plan_adjust(orm_query_plan *plan, vstr column,
                             orm_assignment_op_t operation, orm_value_t amount,
                             const orm_limits *limits, orm_error_t *error);
orm_status_t orm_plan_add_predicate(orm_query_plan *plan, vstr column,
                                    orm_compare_t comparison,
                                    orm_value_t value,
                                    const orm_limits *limits,
                                    orm_error_t *error);
orm_status_t orm_plan_add_key(orm_query_plan *plan,
                              const orm_key_part_t *parts,
                              uint32_t part_count, const orm_limits *limits,
                              orm_error_t *error);
orm_status_t orm_plan_add_conditions(orm_query_plan *plan,
                                     const orm_condition_t *terms,
                                     uint32_t count, const orm_limits *limits,
                                     orm_error_t *error);
orm_status_t orm_plan_add_bind(orm_query_plan *plan, orm_value_t value,
                               const orm_limits *limits,
                               orm_error_t *error);
orm_status_t orm_plan_set_order(orm_query_plan *plan, vstr column,
                                orm_order_t order, const orm_limits *limits,
                                orm_error_t *error);
orm_status_t orm_plan_then_by(orm_query_plan *plan, vstr column,
                              orm_order_t order, const orm_limits *limits,
                              orm_error_t *error);
orm_status_t orm_plan_distinct(orm_query_plan *plan, orm_error_t *error);

orm_status_t orm_sqlite_backend_create(const orm_config_t *config,
                                       const orm_limits *limits,
                                       orm_backend *out_backend,
                                       orm_error_t *error);
orm_status_t orm_postgres_backend_create(const orm_config_t *config,
                                         const orm_limits *limits,
                                         orm_backend *out_backend,
                                         orm_error_t *error);

#endif
