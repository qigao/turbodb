#ifndef ORM_DRIVER_PLAN_H
#define ORM_DRIVER_PLAN_H

#include "orm_driver_base.h"
#include "orm.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Candidate SDK: public types only; implementations belong to the host. */
#define ORM_DRIVER_PLAN_SELECT UINT32_C(0)
#define ORM_DRIVER_PLAN_INSERT UINT32_C(1)
#define ORM_DRIVER_PLAN_UPDATE UINT32_C(2)
#define ORM_DRIVER_PLAN_DELETE UINT32_C(3)
#define ORM_DRIVER_PLAN_RAW_SQL UINT32_C(4)
#define ORM_DRIVER_PLAN_SELECT_ALL (UINT32_C(1) << 0)
#define ORM_DRIVER_PLAN_HAS_LIMIT (UINT32_C(1) << 1)
#define ORM_DRIVER_PLAN_HAS_OFFSET (UINT32_C(1) << 2)
#define ORM_DRIVER_PLAN_GROUPED (UINT32_C(1) << 3)
#define ORM_DRIVER_PLAN_ALIASED (UINT32_C(1) << 4)
#define ORM_DRIVER_PLAN_JOINED (UINT32_C(1) << 5)
#define ORM_DRIVER_PLAN_AGGREGATED (UINT32_C(1) << 6)
#define ORM_DRIVER_PLAN_DISTINCT (UINT32_C(1) << 7)
#define ORM_DRIVER_PLAN_ARITHMETIC (UINT32_C(1) << 8)

typedef struct orm_driver_limits {
  orm_driver_header header;
  uint64_t max_parameters;
  uint64_t max_columns;
  uint64_t max_predicates;
  uint64_t max_assignments;
  uint64_t max_query_bytes;
  uint64_t max_parameter_bytes;
  uint64_t max_result_rows;
  uint64_t max_result_bytes;
} orm_driver_limits;

typedef struct orm_driver_value {
  orm_driver_header header;
  /* Explicitly mapped to ORM_VALUE_* by the host; unknown kinds are errors. */
  uint32_t kind;
  uint32_t reserved;
  union {
    int64_t sint;
    uint64_t uint;
    double real;
    uint8_t boolean;
    orm_driver_bytes bytes;
  } data;
} orm_driver_value;

typedef struct orm_driver_plan_meta {
  orm_driver_header header;
  uint32_t kind;
  uint32_t flags;
  orm_driver_bytes table;
  orm_driver_bytes raw_sql;
  uint64_t column_count;
  uint64_t order_count;
  uint64_t assignment_count;
  uint64_t predicate_count;
  uint64_t raw_parameter_count;
  uint64_t limit;
  uint64_t offset;
} orm_driver_plan_meta;

/* For ALIASED or JOINED plans describe requires this full output and the
 * metadata table includes orm_driver_select_metadata_ops. */
typedef struct orm_driver_select_meta {
  orm_driver_plan_meta meta;
  uint64_t join_count;
} orm_driver_select_meta;

/* AGGREGATED requires this complete describe output. WHERE parenthesis
 * metadata (GROUPED) remains independent from SQL GROUP BY keys. */
typedef struct orm_driver_aggregate_meta {
  orm_driver_select_meta selection;
  uint64_t group_count;
  uint64_t having_count;
} orm_driver_aggregate_meta;

typedef struct orm_driver_join {
  orm_driver_header header;
  orm_join_kind_t kind;
  uint32_t reserved;
  orm_driver_bytes table;
  orm_driver_bytes left;
  orm_driver_bytes right;
} orm_driver_join;

typedef struct orm_driver_assignment {
  orm_driver_header header;
  orm_driver_bytes column;
  orm_driver_value value;
} orm_driver_assignment;

/* ARITHMETIC is valid only for UPDATE. Every assignment_at output then
 * requires this full size, including ordinary ORM_ASSIGN_SET entries. */
typedef struct orm_driver_adjustment {
  orm_driver_assignment assignment;
  orm_assignment_op_t operation;
  uint32_t reserved;
} orm_driver_adjustment;

typedef struct orm_driver_predicate {
  orm_driver_header header;
  orm_driver_bytes column;
  uint32_t comparison;
  uint32_t reserved;
  orm_driver_value value;
} orm_driver_predicate;

typedef struct orm_driver_having {
  orm_driver_predicate predicate;
  orm_aggregate_t function;
  uint32_t reserved;
} orm_driver_having;

/* Only for SELECT with ORM_DRIVER_PLAN_GROUPED. Pass &predicate with
 * header.struct_size set to the full size. A prefix-only request fails. */
typedef struct orm_driver_grouped_predicate {
  orm_driver_predicate predicate;
  orm_predicate_group_t group;
} orm_driver_grouped_predicate;

typedef struct orm_driver_ordering {
  orm_driver_header header;
  orm_driver_bytes column;
  uint32_t order;
  uint32_t reserved;
} orm_driver_ordering;

typedef orm_status_t (ORM_DRIVER_CALL *orm_driver_describe_fn)(
    const void *, orm_driver_plan_meta *, orm_error_t *);
typedef orm_status_t (ORM_DRIVER_CALL *orm_driver_column_fn)(
    const void *, uint64_t, orm_driver_bytes *, orm_error_t *);
typedef orm_status_t (ORM_DRIVER_CALL *orm_driver_order_at_fn)(
    const void *, uint64_t, orm_driver_ordering *, orm_error_t *);
typedef orm_status_t (ORM_DRIVER_CALL *orm_driver_assignment_fn)(
    const void *, uint64_t, orm_driver_assignment *, orm_error_t *);
typedef orm_status_t (ORM_DRIVER_CALL *orm_driver_predicate_fn)(
    const void *, uint64_t, orm_driver_predicate *, orm_error_t *);
typedef orm_status_t (ORM_DRIVER_CALL *orm_driver_parameter_fn)(
    const void *, uint64_t, orm_driver_value *, orm_error_t *);

typedef struct orm_driver_plan_metadata_ops {
  orm_driver_header header;
  orm_driver_describe_fn describe;
  orm_driver_column_fn column_at;
  /* Read [0, order_count) in priority order. Zero means no ORDER BY. */
  orm_driver_order_at_fn order_at;
} orm_driver_plan_metadata_ops;

typedef struct orm_driver_select_metadata_ops {
  orm_driver_plan_metadata_ops base;
  orm_driver_column_fn alias_at;
  orm_status_t (ORM_DRIVER_CALL *join_at)(
      const void *, uint64_t, orm_driver_join *, orm_error_t *);
} orm_driver_select_metadata_ops;

typedef struct orm_driver_aggregate_ops {
  orm_driver_select_metadata_ops selection;
  orm_status_t (ORM_DRIVER_CALL *function_at)(
      const void *, uint64_t, orm_aggregate_t *, orm_error_t *);
  orm_driver_column_fn group_at;
  orm_status_t (ORM_DRIVER_CALL *having_at)(
      const void *, uint64_t, orm_driver_having *, orm_error_t *);
} orm_driver_aggregate_ops;

typedef struct orm_driver_plan_value_ops {
  orm_driver_header header;
  orm_driver_assignment_fn assignment_at;
  orm_driver_predicate_fn predicate_at;
  orm_driver_parameter_fn raw_parameter_at;
} orm_driver_plan_value_ops;

typedef struct orm_driver_plan_view {
  orm_driver_header header;
  const void *context;
  orm_driver_table metadata;
  orm_driver_table values;
} orm_driver_plan_view;

/* Accessor indices are zero-based. Views borrow a frozen host plan for the
 * entire execution lease. This DTO alone does not acquire that lease (#28). */
#ifdef __cplusplus
}
#endif
#endif
