#include "orm_driver_plan_view.h"

#include <string.h>

#define VIEW_HEADER(T) {(uint32_t)sizeof(T), ORM_DRIVER_ABI_VERSION}
#define VIEW_TABLE(p) {(p), (uint32_t)sizeof(*(p)), 0u}

_Static_assert(sizeof(size_t) <= sizeof(uint64_t),
               "driver indices must represent native container sizes");

/* Borrowing and each accessor use O(1) auxiliary storage, allocate nothing and
 * leave the frozen plan unchanged. Byte lengths come from tstr, never strlen. */
static orm_status_t view_result(orm_error_t *error, orm_status_t status) {
  orm_error_init(error);
  orm_error_set(error, status, NULL);
  return status;
}

static orm_status_t view_output_begin(void *out, size_t known_bytes) {
  orm_driver_header_v1 header;
  if (out == NULL) return ORM_STATUS_INVALID_ARGUMENT;
  /* The caller guarantees readable header storage even for an invalid header.
   * Do not trust struct_size as permission to read or clear an unknown tail. */
  memcpy(&header, out, sizeof(header));
  if (header.abi_version != ORM_DRIVER_ABI_VERSION ||
      header.struct_size < known_bytes)
    return ORM_STATUS_ABI_MISMATCH;
  if (header.struct_size > ORM_DRIVER_DESCRIPTOR_MAX_BYTES)
    return ORM_STATUS_LIMIT_EXCEEDED;
  memset((unsigned char *)out + sizeof(header), 0, known_bytes - sizeof(header));
  return ORM_STATUS_OK;
}

static orm_driver_bytes_v1 view_bytes(tstr text) {
  const orm_driver_bytes_v1 value = {text, text == NULL ? 0u : (uint64_t)tstr_len(text)};
  return value;
}

static orm_status_t view_kind(orm_query_kind kind, uint32_t *out) {
  switch (kind) {
    case ORM_QUERY_SELECT: *out = ORM_DRIVER_PLAN_SELECT; break;
    case ORM_QUERY_INSERT: *out = ORM_DRIVER_PLAN_INSERT; break;
    case ORM_QUERY_UPDATE: *out = ORM_DRIVER_PLAN_UPDATE; break;
    case ORM_QUERY_DELETE: *out = ORM_DRIVER_PLAN_DELETE; break;
    case ORM_QUERY_RAW: *out = ORM_DRIVER_PLAN_RAW_SQL; break;
    default: return ORM_STATUS_INVALID_ARGUMENT;
  }
  return ORM_STATUS_OK;
}

static orm_status_t view_comparison(orm_compare_t comparison, uint32_t *out) {
  switch (comparison) {
    case ORM_COMPARE_EQUAL: *out = ORM_COMPARE_EQUAL; break;
    case ORM_COMPARE_NOT_EQUAL: *out = ORM_COMPARE_NOT_EQUAL; break;
    case ORM_COMPARE_LESS: *out = ORM_COMPARE_LESS; break;
    case ORM_COMPARE_LESS_EQUAL: *out = ORM_COMPARE_LESS_EQUAL; break;
    case ORM_COMPARE_GREATER: *out = ORM_COMPARE_GREATER; break;
    case ORM_COMPARE_GREATER_EQUAL: *out = ORM_COMPARE_GREATER_EQUAL; break;
    case ORM_COMPARE_LIKE: *out = ORM_COMPARE_LIKE; break;
    case ORM_COMPARE_NOT_LIKE: *out = ORM_COMPARE_NOT_LIKE; break;
    default: return ORM_STATUS_INVALID_ARGUMENT;
  }
  return ORM_STATUS_OK;
}

/* out is an internal temporary, not the caller's partially constructed DTO. */
static orm_status_t view_value(const orm_owned_value *owned, orm_driver_value_v1 *out) {
  const orm_driver_header_v1 header = VIEW_HEADER(orm_driver_value_v1);
  memset(out, 0, sizeof(*out));
  out->header = header;
  switch (owned->kind) {
    case ORM_VALUE_NULL:
      out->kind = ORM_VALUE_NULL;
      break;
    case ORM_VALUE_INT64:
      out->kind = ORM_VALUE_INT64; out->data.sint = owned->data.int64_value;
      break;
    case ORM_VALUE_UINT64:
      out->kind = ORM_VALUE_UINT64; out->data.uint = owned->data.uint64_value;
      break;
    case ORM_VALUE_DOUBLE:
      out->kind = ORM_VALUE_DOUBLE; out->data.real = owned->data.double_value;
      break;
    case ORM_VALUE_BOOLEAN:
      if (owned->data.boolean_value > 1u) return ORM_STATUS_INVALID_ARGUMENT;
      out->kind = ORM_VALUE_BOOLEAN; out->data.boolean = owned->data.boolean_value;
      break;
    case ORM_VALUE_TEXT:
      out->kind = ORM_VALUE_TEXT; out->data.bytes = view_bytes(owned->bytes);
      break;
    case ORM_VALUE_BLOB:
      out->kind = ORM_VALUE_BLOB; out->data.bytes = view_bytes(owned->bytes);
      break;
    default:
      return ORM_STATUS_INVALID_ARGUMENT;
  }
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL view_describe(const void *context,
    orm_driver_plan_meta *out, orm_error_t *error) {
  const orm_query_plan *plan = context;
  const bool aliased = plan && orm_plan_aliased(plan);
  const bool aggregated = plan && orm_plan_aggregated(plan);
  const size_t joins = plan ? vec_size(&plan->joins) : 0u;
  const size_t size = aggregated ? sizeof(orm_driver_aggregate_meta) :
      aliased || joins ? sizeof(orm_driver_select_meta) : sizeof(*out);
  orm_status_t status = view_output_begin(out, size);
  uint32_t kind;
  if (status != ORM_STATUS_OK) return view_result(error, status);
  if (plan == NULL) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  status = view_kind(plan->kind, &kind);
  if (status != ORM_STATUS_OK) return view_result(error, status);
  out->kind = kind;
  out->flags = (plan->select_all ? ORM_DRIVER_PLAN_SELECT_ALL : 0u) |
               (plan->distinct ? ORM_DRIVER_PLAN_DISTINCT : 0u) |
               (plan->has_limit ? ORM_DRIVER_PLAN_HAS_LIMIT : 0u) |
               (plan->has_offset ? ORM_DRIVER_PLAN_HAS_OFFSET : 0u) |
               (plan->has_groups ? ORM_DRIVER_PLAN_GROUPED : 0u) |
               (plan->has_adjustments ? ORM_DRIVER_PLAN_ARITHMETIC : 0u) |
               (aliased ? ORM_DRIVER_PLAN_ALIASED : 0u) |
               (joins ? ORM_DRIVER_PLAN_JOINED : 0u) |
               (aggregated ? ORM_DRIVER_PLAN_AGGREGATED : 0u);
  if (aliased || joins) ((orm_driver_select_meta *)out)->join_count = joins;
  if (aggregated) {
    orm_driver_aggregate_meta *details = (orm_driver_aggregate_meta *)out;
    details->group_count = vec_size(&plan->group_by);
    details->having_count = vec_size(&plan->having);
  }
  out->table = view_bytes(plan->table);
  out->raw_sql = view_bytes(plan->raw_sql);
  out->column_count = (uint64_t)vec_size(&plan->columns);
  out->order_count = (uint64_t)vec_size(&plan->order_by);
  out->assignment_count = (uint64_t)vec_size(&plan->assignments);
  out->predicate_count = (uint64_t)vec_size(&plan->predicates);
  out->raw_parameter_count = (uint64_t)vec_size(&plan->raw_parameters);
  out->limit = plan->limit; out->offset = plan->offset;
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_column(const void *context, uint64_t index,
    orm_driver_bytes_v1 *out, orm_error_t *error) {
  const orm_query_plan *plan = context;
  if (out != NULL) memset(out, 0, sizeof(*out));
  if (plan == NULL || out == NULL) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (index >= (uint64_t)vec_size(&plan->columns))
    return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const orm_select_column *column = vec_at_const(&plan->columns, (size_t)index);
  *out = view_bytes(column->name);
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_alias(const void *context, uint64_t index,
    orm_driver_bytes_v1 *out, orm_error_t *error) {
  const orm_query_plan *plan = context;
  if (out) memset(out, 0, sizeof(*out));
  if (!plan || !out) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (!orm_plan_aliased(plan) || index >= vec_size(&plan->columns))
    return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const orm_select_column *column = vec_at_const(&plan->columns, (size_t)index);
  *out = view_bytes(column->alias);
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_function(const void *context, uint64_t index,
    orm_aggregate_t *out, orm_error_t *error) {
  const orm_query_plan *plan = context;
  if (out) *out = ORM_AGG_NONE;
  if (!plan || !out) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (index >= vec_size(&plan->columns)) return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const orm_select_column *column = vec_at_const(&plan->columns, (size_t)index);
  *out = column->function;
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_group(const void *context, uint64_t index,
    orm_driver_bytes_v1 *out, orm_error_t *error) {
  const orm_query_plan *plan = context;
  if (out) memset(out, 0, sizeof(*out));
  if (!plan || !out) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (index >= vec_size(&plan->group_by)) return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const tstr *key = vec_at_const(&plan->group_by, (size_t)index);
  *out = view_bytes(*key);
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_having(const void *context, uint64_t index,
    orm_driver_having *out, orm_error_t *error) {
  const orm_query_plan *plan = context;
  orm_status_t status = view_output_begin(out, sizeof(*out));
  if (status != ORM_STATUS_OK) return view_result(error, status);
  if (!plan) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (index >= vec_size(&plan->having)) return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const orm_predicate *term = vec_at_const(&plan->having, (size_t)index);
  orm_driver_value_v1 value;
  uint32_t comparison;
  status = view_comparison(term->comparison, &comparison);
  if (status == ORM_STATUS_OK) status = view_value(&term->value, &value);
  if (status != ORM_STATUS_OK) return view_result(error, status);
  out->function = term->function;
  out->predicate.column = view_bytes(term->column);
  out->predicate.comparison = comparison;
  out->predicate.value = value;
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_join(const void *context, uint64_t index,
    orm_driver_join *out, orm_error_t *error) {
  const orm_query_plan *plan = context;
  const orm_status_t status = view_output_begin(out, sizeof(*out));
  if (status != ORM_STATUS_OK) return view_result(error, status);
  if (!plan) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (index >= vec_size(&plan->joins)) return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const orm_join *item = vec_at_const(&plan->joins, (size_t)index);
  out->kind = item->kind;
  out->table = view_bytes(item->table);
  out->left = view_bytes(item->left);
  out->right = view_bytes(item->right);
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_order_at(const void *context, uint64_t index,
    orm_driver_ordering *out, orm_error_t *error) {
  orm_status_t status = view_output_begin(out, sizeof(*out));
  const orm_query_plan *plan = context;
  if (status != ORM_STATUS_OK) return view_result(error, status);
  if (plan == NULL) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (index >= (uint64_t)vec_size(&plan->order_by))
    return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const orm_ordering *key = vec_at_const(&plan->order_by, (size_t)index);
  if (key->order != ORM_ORDER_ASCENDING && key->order != ORM_ORDER_DESCENDING)
    return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  out->order = (uint32_t)key->order;
  out->column = view_bytes(key->column);
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_assignment(const void *context, uint64_t index,
    orm_driver_assignment_v1 *out, orm_error_t *error) {
  const orm_query_plan *plan = context;
  const size_t bytes = plan && plan->has_adjustments
      ? sizeof(orm_driver_adjustment) : sizeof(*out);
  orm_status_t status = view_output_begin(out, bytes);
  orm_driver_value_v1 value;
  if (status != ORM_STATUS_OK) return view_result(error, status);
  if (plan == NULL) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (index >= (uint64_t)vec_size(&plan->assignments))
    return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const orm_assignment *assignment = vec_at_const(&plan->assignments, (size_t)index);
  if (plan->has_adjustments)
    ((orm_driver_adjustment *)out)->operation = assignment->operation;
  else if (assignment->operation != ORM_ASSIGN_SET)
    return view_result(error, ORM_STATUS_INVALID_STATE);
  status = view_value(&assignment->value, &value);
  if (status != ORM_STATUS_OK) return view_result(error, status);
  out->column = view_bytes(assignment->column);
  memcpy(&out->value, &value, sizeof(value));
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_predicate(const void *context, uint64_t index,
    orm_driver_predicate_v1 *out, orm_error_t *error) {
  const orm_query_plan *plan = context;
  const size_t bytes = plan && plan->has_groups
      ? sizeof(orm_driver_grouped_predicate) : sizeof(*out);
  orm_status_t status = view_output_begin(out, bytes);
  orm_driver_value_v1 value;
  uint32_t comparison;
  if (status != ORM_STATUS_OK) return view_result(error, status);
  if (plan == NULL) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (index >= (uint64_t)vec_size(&plan->predicates))
    return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const orm_predicate *predicate = vec_at_const(&plan->predicates, (size_t)index);
  status = view_comparison(predicate->comparison, &comparison);
  if (status != ORM_STATUS_OK) return view_result(error, status);
  status = view_value(&predicate->value, &value);
  if (status != ORM_STATUS_OK) return view_result(error, status);
  out->column = view_bytes(predicate->column);
  out->comparison = comparison;
  memcpy(&out->value, &value, sizeof(value));
  if (plan->has_groups)
    ((orm_driver_grouped_predicate *)out)->group = predicate->group;
  return view_result(error, ORM_STATUS_OK);
}

static orm_status_t ORM_DRIVER_CALL view_parameter(const void *context, uint64_t index,
    orm_driver_value_v1 *out, orm_error_t *error) {
  orm_status_t status = view_output_begin(out, sizeof(*out));
  const orm_query_plan *plan = context;
  orm_driver_value_v1 value;
  if (status != ORM_STATUS_OK) return view_result(error, status);
  if (plan == NULL) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (index >= (uint64_t)vec_size(&plan->raw_parameters))
    return view_result(error, ORM_STATUS_OUT_OF_RANGE);
  const orm_owned_value *owned = vec_at_const(&plan->raw_parameters, (size_t)index);
  status = view_value(owned, &value);
  if (status != ORM_STATUS_OK) return view_result(error, status);
  value.header = out->header;
  memcpy(out, &value, sizeof(value));
  return view_result(error, ORM_STATUS_OK);
}

static const orm_driver_plan_metadata_ops metadata_ops = {
    VIEW_HEADER(orm_driver_plan_metadata_ops), view_describe, view_column, view_order_at};
static const orm_driver_select_metadata_ops select_ops = {
    {VIEW_HEADER(orm_driver_select_metadata_ops), view_describe, view_column, view_order_at},
    view_alias, view_join};
static const orm_driver_aggregate_ops aggregate_ops = {
    {{VIEW_HEADER(orm_driver_aggregate_ops), view_describe, view_column, view_order_at},
     view_alias, view_join},
    view_function, view_group, view_having};
static const orm_driver_plan_value_ops_v1 value_ops = {
    VIEW_HEADER(orm_driver_plan_value_ops_v1), view_assignment, view_predicate, view_parameter};

const orm_driver_plan_metadata_ops *orm_driver_plan_metadata_services(void) {
  return &metadata_ops;
}

const orm_driver_plan_value_ops_v1 *orm_driver_plan_value_services_v1(void) {
  return &value_ops;
}

orm_status_t orm_driver_plan_borrow(const orm_query_plan *plan,
    orm_driver_plan_view_v1 *out, orm_error_t *error) {
  uint32_t kind;
  if (out != NULL) memset(out, 0, sizeof(*out));
  if (plan == NULL || out == NULL) return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  if (orm_plan_aggregated(plan) && !orm_plan_aliased(plan))
    return view_result(error, ORM_STATUS_INVALID_STATE);
  if (!orm_distinct_valid(plan))
    return view_result(error, ORM_STATUS_INVALID_ARGUMENT);
  orm_status_t status = view_kind(plan->kind, &kind);
  if (status != ORM_STATUS_OK) return view_result(error, status);
  orm_driver_plan_view_v1 view = {
      VIEW_HEADER(orm_driver_plan_view_v1), plan,
      VIEW_TABLE(&metadata_ops), VIEW_TABLE(&value_ops)};
  if (orm_plan_aggregated(plan))
    view.metadata = (orm_driver_table_v1)VIEW_TABLE(&aggregate_ops);
  else if (orm_plan_aliased(plan) || vec_size(&plan->joins))
    view.metadata = (orm_driver_table_v1)VIEW_TABLE(&select_ops);
  memcpy(out, &view, sizeof(view));
  return view_result(error, ORM_STATUS_OK);
}
