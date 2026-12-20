#include "orm_driver_backend_bridge.h"

#include <tinytest.h>

#include <string.h>

#define H(T) {(uint32_t)sizeof(T), ORM_DRIVER_ABI_VERSION}
#define TABLE(p) {(p), (uint32_t)sizeof(*(p)), 0u}

typedef struct bridge_fixture {
  orm_driver_plan_meta meta;
  orm_driver_ordering orders[2];
  orm_driver_bytes_v1 columns[3];
  orm_driver_bytes_v1 aliases[3];
  orm_driver_join join;
  uint64_t join_count;
  uint64_t group_count;
  uint64_t having_count;
  orm_driver_bytes_v1 group_key;
  orm_driver_having having;
  orm_aggregate_t functions[3];
  orm_driver_assignment_v1 assignments[8];
  orm_assignment_op_t operations[8];
  uint32_t adjustment_reserved;
  orm_driver_predicate_v1 predicates[3];
  orm_predicate_group_t groups[3];
  orm_driver_value_v1 parameters[8];
  uint32_t describe_calls;
  uint32_t column_calls;
  uint32_t ordering_calls;
  uint32_t assignment_calls;
  uint32_t predicate_calls;
  uint32_t parameter_calls;
} bridge_fixture;

static orm_status_t ORM_DRIVER_CALL fake_describe(
    const void *context, orm_driver_plan_meta *out, orm_error_t *error) {
  bridge_fixture *fixture = (bridge_fixture *)context;
  ++fixture->describe_calls;
  (void)error;
  const uint32_t requested = out->header.struct_size;
  *out = fixture->meta;
  if (requested >= sizeof(orm_driver_select_meta))
    ((orm_driver_select_meta *)out)->join_count = fixture->join_count;
  if (requested >= sizeof(orm_driver_aggregate_meta)) {
    ((orm_driver_aggregate_meta *)out)->group_count = fixture->group_count;
    ((orm_driver_aggregate_meta *)out)->having_count = fixture->having_count;
  }
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_function(
    const void *context, uint64_t index, orm_aggregate_t *out, orm_error_t *error) {
  const bridge_fixture *fixture = context;
  (void)error;
  if (index >= 3u) return ORM_STATUS_OUT_OF_RANGE;
  *out = fixture->functions[index];
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_group(
    const void *context, uint64_t index, orm_driver_bytes_v1 *out, orm_error_t *error) {
  const bridge_fixture *fixture = context;
  (void)error;
  if (index >= fixture->group_count) return ORM_STATUS_OUT_OF_RANGE;
  *out = fixture->group_key;
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_having(
    const void *context, uint64_t index, orm_driver_having *out, orm_error_t *error) {
  const bridge_fixture *fixture = context;
  (void)error;
  if (index >= fixture->having_count) return ORM_STATUS_OUT_OF_RANGE;
  *out = fixture->having;
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_alias(
    const void *context, uint64_t index, orm_driver_bytes_v1 *out, orm_error_t *error) {
  const bridge_fixture *fixture = context;
  (void)error;
  if (index >= fixture->meta.column_count) return ORM_STATUS_OUT_OF_RANGE;
  *out = fixture->aliases[index];
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_join(
    const void *context, uint64_t index, orm_driver_join *out, orm_error_t *error) {
  const bridge_fixture *fixture = context;
  (void)error;
  if (index != 0u) return ORM_STATUS_OUT_OF_RANGE;
  *out = fixture->join;
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_column(
    const void *context, uint64_t index, orm_driver_bytes_v1 *out,
    orm_error_t *error) {
  bridge_fixture *fixture = (bridge_fixture *)context;
  ++fixture->column_calls;
  (void)error;
  if (index >= fixture->meta.column_count) return ORM_STATUS_OUT_OF_RANGE;
  *out = fixture->columns[index];
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_ordering(
    const void *context, uint64_t index, orm_driver_ordering *out, orm_error_t *error) {
  bridge_fixture *fixture = (bridge_fixture *)context;
  ++fixture->ordering_calls;
  (void)error;
  if (index >= fixture->meta.order_count || index >= 2u) return ORM_STATUS_OUT_OF_RANGE;
  *out = fixture->orders[index];
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_assignment(
    const void *context, uint64_t index, orm_driver_assignment_v1 *out,
    orm_error_t *error) {
  bridge_fixture *fixture = (bridge_fixture *)context;
  ++fixture->assignment_calls;
  (void)error;
  if (index >= fixture->meta.assignment_count) return ORM_STATUS_OUT_OF_RANGE;
  const uint32_t requested = out->header.struct_size;
  *out = fixture->assignments[index];
  if (requested >= sizeof(orm_driver_adjustment) &&
      out->header.struct_size == sizeof(orm_driver_adjustment)) {
    orm_driver_adjustment *dto = (orm_driver_adjustment *)out;
    dto->operation = fixture->operations[index];
    dto->reserved = fixture->adjustment_reserved;
  }
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_predicate(
    const void *context, uint64_t index, orm_driver_predicate_v1 *out,
    orm_error_t *error) {
  bridge_fixture *fixture = (bridge_fixture *)context;
  ++fixture->predicate_calls;
  (void)error;
  if (index >= fixture->meta.predicate_count) return ORM_STATUS_OUT_OF_RANGE;
  const uint32_t requested = out->header.struct_size;
  *out = fixture->predicates[index];
  if (requested >= sizeof(orm_driver_grouped_predicate) &&
      out->header.struct_size == sizeof(orm_driver_grouped_predicate))
    ((orm_driver_grouped_predicate *)out)->group = fixture->groups[index];
  return ORM_STATUS_OK;
}

static orm_status_t ORM_DRIVER_CALL fake_parameter(
    const void *context, uint64_t index, orm_driver_value_v1 *out,
    orm_error_t *error) {
  bridge_fixture *fixture = (bridge_fixture *)context;
  ++fixture->parameter_calls;
  (void)error;
  if (index >= fixture->meta.raw_parameter_count) return ORM_STATUS_OUT_OF_RANGE;
  *out = fixture->parameters[index];
  return ORM_STATUS_OK;
}

static const orm_driver_plan_metadata_ops metadata_ops = {
    H(orm_driver_plan_metadata_ops),
    fake_describe, fake_column, fake_ordering};
static const orm_driver_plan_value_ops_v1 value_ops = {
    H(orm_driver_plan_value_ops_v1),
    fake_assignment, fake_predicate, fake_parameter};

static orm_driver_limits_v1 limits(void) {
  const orm_driver_limits_v1 value = {
      H(orm_driver_limits_v1),
      16u, 16u, 16u, 16u,
      4096u, 4096u, 1024u, 65536u};
  return value;
}

static orm_driver_plan_view_v1 view(bridge_fixture *fixture) {
  const orm_driver_plan_view_v1 value = {
      H(orm_driver_plan_view_v1), fixture,
      TABLE(&metadata_ops), TABLE(&value_ops)};
  return value;
}

static orm_driver_value_v1 value_null(void) {
  const orm_driver_value_v1 value = {
      H(orm_driver_value_v1), ORM_VALUE_NULL, 0u, {0}};
  return value;
}
static orm_driver_value_v1 value_sint(int64_t v) {
  orm_driver_value_v1 value = {
      H(orm_driver_value_v1), ORM_VALUE_INT64, 0u, {0}};
  value.data.sint = v;
  return value;
}
static orm_driver_value_v1 value_uint(uint64_t v) {
  orm_driver_value_v1 value = {
      H(orm_driver_value_v1), ORM_VALUE_UINT64, 0u, {0}};
  value.data.uint = v;
  return value;
}
static orm_driver_value_v1 value_real(double v) {
  orm_driver_value_v1 value = {
      H(orm_driver_value_v1), ORM_VALUE_DOUBLE, 0u, {0}};
  value.data.real = v;
  return value;
}
static orm_driver_value_v1 value_bool(uint8_t v) {
  orm_driver_value_v1 value = {
      H(orm_driver_value_v1), ORM_VALUE_BOOLEAN, 0u, {0}};
  value.data.boolean = v;
  return value;
}
static orm_driver_value_v1 value_bytes(uint32_t kind, void *data, size_t size) {
  orm_driver_value_v1 value = {
      H(orm_driver_value_v1), kind, 0u, {0}};
  value.data.bytes.data = data;
  value.data.bytes.size = size;
  return value;
}

static void reset_fixture(bridge_fixture *fixture, uint32_t kind) {
  memset(fixture, 0, sizeof(*fixture));
  fixture->meta.header = (orm_driver_header_v1)H(orm_driver_plan_meta);
  fixture->meta.kind = kind;
  for (size_t i = 0; i < 2u; ++i)
    fixture->orders[i].header = (orm_driver_header_v1)H(orm_driver_ordering);
}

static void set_assignment(bridge_fixture *fixture, size_t index,
                           const char *column, orm_driver_value_v1 value) {
  fixture->assignments[index].header =
      (orm_driver_header_v1)H(orm_driver_assignment_v1);
  fixture->assignments[index].column.data = column;
  fixture->assignments[index].column.size = strlen(column);
  fixture->assignments[index].value = value;
}

static void set_predicate(bridge_fixture *fixture, size_t index,
                          const char *column, uint32_t comparison,
                          orm_driver_value_v1 value) {
  fixture->predicates[index].header =
      (orm_driver_header_v1)H(orm_driver_predicate_v1);
  fixture->predicates[index].column.data = column;
  fixture->predicates[index].column.size = strlen(column);
  fixture->predicates[index].comparison = comparison;
  fixture->predicates[index].value = value;
}

static void check_kind(bridge_fixture *fixture, uint32_t driver_kind,
                       orm_query_kind expected) {
  orm_driver_limits_v1 lim = limits();
  orm_driver_plan_view_v1 v = view(fixture);
  orm_query_plan plan;
  orm_error_t error;
  fixture->meta.kind = driver_kind;
  check_equal(orm_driver_backend_plan_materialize(
                  &v, &lim, &plan, &error),
              ORM_STATUS_OK);
  check_equal(plan.kind, expected);
  orm_driver_backend_plan_destroy(&plan);
}

spec("Driver backend plan bridge") {
  it("requires complete arithmetic metadata and rejects inconsistent UPDATE operations") {
    bridge_fixture fixture;
    reset_fixture(&fixture, ORM_DRIVER_PLAN_UPDATE);
    fixture.meta.flags = ORM_DRIVER_PLAN_ARITHMETIC;
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.assignment_count = 2u;
    set_assignment(&fixture, 0u, "label", value_null());
    set_assignment(&fixture, 1u, "stock", value_sint(4));
    fixture.operations[1] = ORM_ASSIGN_SUBTRACT;
    orm_driver_limits_v1 lim = limits();
    orm_driver_plan_view_v1 v = view(&fixture);
    orm_query_plan plan;
    orm_error_t error;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    for (size_t i = 0; i < 2; ++i)
      fixture.assignments[i].header.struct_size = sizeof(orm_driver_adjustment);
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_OK);
    check_true(plan.has_adjustments);
    const orm_assignment *first = vec_at_const(&plan.assignments, 0);
    const orm_assignment *second = vec_at_const(&plan.assignments, 1);
    check_equal(first->operation, ORM_ASSIGN_SET);
    check_equal(second->operation, ORM_ASSIGN_SUBTRACT);
    check_equal(second->value.data.int64_value, INT64_C(4));
    orm_driver_backend_plan_destroy(&plan);
    fixture.adjustment_reserved = 1;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    fixture.adjustment_reserved = 0;
    fixture.operations[1] = 99;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.operations[1] = ORM_ASSIGN_SET;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.operations[1] = ORM_ASSIGN_ADD;
    fixture.assignments[1].value = value_null();
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_NULL_VALUE);
    fixture.assignments[1].value = value_bool(1u);
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_TYPE_ERROR);
    fixture.assignments[1].value = value_real(-1.0);
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_OUT_OF_RANGE);
    fixture.assignments[1].value = value_uint(3);
    fixture.assignments[1].column = (orm_driver_bytes_v1){"LABEL", 5u};
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(vec_size(&plan.assignments), (size_t)0);
    fixture.meta.kind = ORM_DRIVER_PLAN_INSERT;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.meta.kind = ORM_DRIVER_PLAN_SELECT;
    fixture.meta.assignment_count = 0;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
  }

  it("checks grouping, aggregate functions and HAVING before retaining driver data") {
    bridge_fixture fixture;
    reset_fixture(&fixture, ORM_DRIVER_PLAN_SELECT);
    fixture.meta.header.struct_size = sizeof(orm_driver_aggregate_meta);
    fixture.meta.flags = ORM_DRIVER_PLAN_AGGREGATED | ORM_DRIVER_PLAN_ALIASED;
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.column_count = 2u;
    fixture.columns[0] = (orm_driver_bytes_v1){"items.k", 7u};
    fixture.aliases[0] = (orm_driver_bytes_v1){"k", 1u};
    fixture.aliases[1] = (orm_driver_bytes_v1){"n", 1u};
    fixture.functions[1] = ORM_AGG_COUNT_ALL;
    fixture.having_count = 1u;
    fixture.having.predicate.header = (orm_driver_header_v1)H(orm_driver_having);
    fixture.having.predicate.comparison = ORM_COMPARE_GREATER;
    fixture.having.predicate.value = value_sint(3);
    fixture.having.function = ORM_AGG_COUNT_ALL;
    fixture.group_key = fixture.columns[0];
    orm_driver_limits_v1 lim = limits();
    orm_driver_plan_view_v1 v = view(&fixture);
    orm_driver_aggregate_ops ops = {
        {{H(orm_driver_aggregate_ops), fake_describe, fake_column, fake_ordering}, fake_alias, NULL},
        fake_function, fake_group, NULL};
    v.metadata = (orm_driver_table_v1)TABLE(&ops);
    orm_query_plan plan;
    orm_error_t error;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    ops.having_at = fake_having;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.group_count = 2u;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.group_count = 1u;
    fixture.having_count = UINT64_MAX;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_LIMIT_EXCEEDED);
    fixture.having_count = 1u;
    fixture.having.predicate.reserved = 1u;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    fixture.having.predicate.reserved = 0u;
    fixture.functions[1] = 501;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.functions[1] = ORM_AGG_COUNT_ALL;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_OK);
    const orm_predicate *term = vec_at_const(&plan.having, 0);
    check_equal(term->function, ORM_AGG_COUNT_ALL);
    check_equal(term->value.data.int64_value, INT64_C(3));
    orm_driver_backend_plan_destroy(&plan);

    fixture.functions[1] = ORM_AGG_COUNT_DISTINCT;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.columns[1] = (orm_driver_bytes_v1){"items.n", 7u};
    fixture.having.function = ORM_AGG_MIN_INT64;
    fixture.having.predicate.column = fixture.columns[1];
    fixture.having.predicate.value.kind = ORM_VALUE_DOUBLE;
    fixture.having.predicate.value.data.real = 2.5;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.having.function = ORM_AGG_MIN_DOUBLE;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_OK);
    const orm_select_column *column = vec_at_const(&plan.columns, 1);
    check_equal(column->function, ORM_AGG_COUNT_DISTINCT);
    term = vec_at_const(&plan.having, 0);
    check_equal(term->function, ORM_AGG_MIN_DOUBLE);
    check_true(term->value.data.double_value == 2.5);
    orm_driver_backend_plan_destroy(&plan);
  }

  it("owns projected aliases and rejects incomplete or inconsistent JOIN metadata") {
    bridge_fixture fixture;
    reset_fixture(&fixture, ORM_DRIVER_PLAN_SELECT);
    char alias[] = "ownerId";
    char left[] = "items.owner";
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.column_count = 2u;
    fixture.meta.flags = ORM_DRIVER_PLAN_ALIASED | ORM_DRIVER_PLAN_JOINED;
    fixture.columns[0] = (orm_driver_bytes_v1){"items.id", 8u};
    fixture.columns[1] = (orm_driver_bytes_v1){"people.id", 9u};
    fixture.aliases[0] = (orm_driver_bytes_v1){"itemId", 6u};
    fixture.aliases[1] = (orm_driver_bytes_v1){alias, strlen(alias)};
    fixture.join = (orm_driver_join){H(orm_driver_join), ORM_JOIN_LEFT, 0u,
        {"people", 6u}, {left, strlen(left)}, {"id", 2u}};
    orm_driver_limits_v1 lim = limits();
    orm_driver_plan_view_v1 v = view(&fixture);
    orm_query_plan plan;
    orm_error_t error;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    orm_driver_select_metadata_ops ops = {
        {H(orm_driver_select_metadata_ops), fake_describe, fake_column, fake_ordering},
        fake_alias, NULL};
    v.metadata = (orm_driver_table_v1)TABLE(&ops);
    fixture.meta.header.struct_size = sizeof(orm_driver_select_meta);
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    ops.join_at = fake_join;
    v.metadata.bytes--;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    v.metadata.bytes++;
    ops.base.column_at = NULL;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    ops.base.column_at = fake_column;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.join_count = UINT64_MAX;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_LIMIT_EXCEEDED);
    fixture.join_count = 1u;
    fixture.aliases[0] = (orm_driver_bytes_v1){"OWNERID", 7u};
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.aliases[0] = (orm_driver_bytes_v1){"itemId", 6u};
    left[0] = 'X';
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    left[0] = 'i';
    fixture.join.reserved = 1u;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    fixture.join.reserved = 0u;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_OK);
    left[0] = alias[0] = 'X';
    const orm_select_column *second = vec_at_const(&plan.columns, 1u);
    const orm_join *join = vec_at_const(&plan.joins, 0u);
    check_equal(strcmp(second->alias, "ownerId"), 0);
    check_equal(strcmp(join->left, "items.owner"), 0);
    check_equal(join->kind, ORM_JOIN_LEFT);
    orm_driver_backend_plan_destroy(&plan);
  }

  it("validates grouped predicate sizes and balance before publishing a driver plan") {
    bridge_fixture fixture;
    reset_fixture(&fixture, ORM_DRIVER_PLAN_SELECT);
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.flags = ORM_DRIVER_PLAN_SELECT_ALL | ORM_DRIVER_PLAN_GROUPED;
    fixture.meta.predicate_count = 2u;
    set_predicate(&fixture, 0u, "a", ORM_COMPARE_EQUAL, value_sint(1));
    set_predicate(&fixture, 1u, "b", ORM_COMPARE_EQUAL, value_sint(2));
    orm_driver_limits_v1 lim = limits();
    orm_driver_plan_view_v1 v = view(&fixture);
    orm_query_plan plan;
    orm_error_t error;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error),
                ORM_STATUS_ABI_MISMATCH);
    fixture.predicates[0].header.struct_size = sizeof(orm_driver_grouped_predicate);
    fixture.predicates[1].header.struct_size = sizeof(orm_driver_grouped_predicate);
    fixture.groups[0].opens = 1;
    fixture.groups[1].join_or = 1;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error),
                ORM_STATUS_INVALID_ARGUMENT);
    fixture.groups[1].closes = 1;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_OK);
    check_true(plan.has_groups);
    const orm_predicate *second = vec_at_const(&plan.predicates, 1);
    check_equal(second->group.join_or, 1u);
    check_equal(second->group.closes, 1u);
    orm_driver_backend_plan_destroy(&plan);
  }

  it("materializes SELECT metadata through public callbacks and owns views") {
    bridge_fixture fixture;
    reset_fixture(&fixture, ORM_DRIVER_PLAN_SELECT);
    char table[] = "public.items";
    char first[] = "id";
    char second[] = "name";
    char order[] = "public.items.id";
    fixture.meta.table = (orm_driver_bytes_v1){table, strlen(table)};
    fixture.meta.column_count = 2u;
    fixture.meta.flags = ORM_DRIVER_PLAN_HAS_LIMIT | ORM_DRIVER_PLAN_HAS_OFFSET;
    fixture.meta.limit = 7u;
    fixture.meta.offset = 3u;
    fixture.columns[0] = (orm_driver_bytes_v1){first, strlen(first)};
    fixture.columns[1] = (orm_driver_bytes_v1){second, strlen(second)};
    fixture.meta.order_count = 2u;
    fixture.orders[0].order = ORM_ORDER_DESCENDING;
    fixture.orders[0].column = (orm_driver_bytes_v1){order, strlen(order)};
    fixture.orders[1].order = ORM_ORDER_ASCENDING;
    fixture.orders[1].column = fixture.columns[1];

    orm_driver_limits_v1 lim = limits();
    orm_driver_plan_view_v1 v = view(&fixture);
    orm_query_plan plan;
    orm_error_t error;
    check_equal(orm_driver_backend_plan_materialize(
                    &v, &lim, &plan, &error),
                ORM_STATUS_OK);
    check_equal(plan.kind, ORM_QUERY_SELECT);
    check_equal(strcmp(plan.table, "public.items"), 0);
    check_equal(vec_size(&plan.columns), (size_t)2u);
    check_equal(strcmp(((orm_select_column *)vec_at(&plan.columns, 0u))->name, "id"), 0);
    check_equal(strcmp(((orm_select_column *)vec_at(&plan.columns, 1u))->name, "name"), 0);
    check_true(plan.has_limit);
    check_true(plan.has_offset);
    check_equal(plan.limit, UINT64_C(7));
    check_equal(plan.offset, UINT64_C(3));
    check_equal(vec_size(&plan.order_by), (size_t)2);
    const orm_ordering *primary = vec_at_const(&plan.order_by, 0u);
    const orm_ordering *secondary = vec_at_const(&plan.order_by, 1u);
    check_equal(primary->order, ORM_ORDER_DESCENDING);
    check_equal(secondary->order, ORM_ORDER_ASCENDING);

    table[0] = 'X';
    first[0] = 'X';
    second[0] = 'X';
    order[0] = 'X';
    check_equal(strcmp(plan.table, "public.items"), 0);
    check_equal(strcmp(((orm_select_column *)vec_at(&plan.columns, 0u))->name, "id"), 0);
    check_equal(strcmp(primary->column, "public.items.id"), 0);
    check_equal(strcmp(secondary->column, "name"), 0);
    check_equal(fixture.describe_calls, 1u);
    check_equal(fixture.column_calls, 2u);
    check_equal(fixture.ordering_calls, 2u);
    orm_driver_backend_plan_destroy(&plan);
  }

  it("validates the complete order list and rejects malformed DISTINCT plans") {
    bridge_fixture fixture;
    reset_fixture(&fixture, ORM_DRIVER_PLAN_SELECT);
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.flags = ORM_DRIVER_PLAN_DISTINCT;
    fixture.meta.column_count = 1u;
    fixture.columns[0] = (orm_driver_bytes_v1){"id", 2u};
    fixture.orders[0].column = fixture.columns[0];
    fixture.orders[0].order = ORM_ORDER_ASCENDING;
    fixture.orders[1].column = (orm_driver_bytes_v1){"name", 4u};
    fixture.orders[1].order = ORM_ORDER_DESCENDING;
    orm_driver_limits_v1 lim = limits();
    orm_driver_plan_view_v1 v = view(&fixture);
    orm_query_plan plan;
    orm_error_t error;
    fixture.meta.order_count = lim.max_columns + 1u;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(fixture.ordering_calls, 0u);
    fixture.meta.order_count = 2u;
    orm_driver_plan_metadata_ops ops = metadata_ops;
    v.metadata.data = &ops;
    ops.order_at = NULL;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    ops.order_at = fake_ordering;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(vec_size(&plan.order_by), (size_t)0);
    fixture.meta.column_count = 2u;
    fixture.columns[1] = fixture.orders[1].column;
    fixture.orders[1].reserved = 1;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_ABI_MISMATCH);
    fixture.orders[1].reserved = 0;
    fixture.orders[1].order = UINT32_MAX;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.orders[1].order = ORM_ORDER_DESCENDING;
    fixture.orders[1].column = (orm_driver_bytes_v1){"ID", 2u};
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.orders[1].column = fixture.columns[1];
    fixture.meta.order_count = 3u;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_OUT_OF_RANGE);
    check_equal(vec_size(&plan.order_by), (size_t)0);
    fixture.meta.order_count = 2u;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_OK);
    check_true(plan.distinct);
    orm_driver_backend_plan_destroy(&plan);
    reset_fixture(&fixture, ORM_DRIVER_PLAN_DELETE);
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.flags = ORM_DRIVER_PLAN_DISTINCT;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
    fixture.meta.flags = 0;
    fixture.meta.order_count = 1u;
    check_equal(orm_driver_backend_plan_materialize(&v, &lim, &plan, &error), ORM_STATUS_INVALID_ARGUMENT);
  }

  it("materializes every plan kind through the public plan surface") {
    bridge_fixture fixture;
    char text[] = "x";

    reset_fixture(&fixture, ORM_DRIVER_PLAN_SELECT);
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.flags = ORM_DRIVER_PLAN_SELECT_ALL;
    check_kind(&fixture, ORM_DRIVER_PLAN_SELECT, ORM_QUERY_SELECT);

    reset_fixture(&fixture, ORM_DRIVER_PLAN_INSERT);
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.assignment_count = 1u;
    set_assignment(&fixture, 0u, "name",
                   value_bytes(ORM_VALUE_TEXT, text, 1u));
    check_kind(&fixture, ORM_DRIVER_PLAN_INSERT, ORM_QUERY_INSERT);

    reset_fixture(&fixture, ORM_DRIVER_PLAN_UPDATE);
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.assignment_count = 1u;
    fixture.meta.predicate_count = 1u;
    set_assignment(&fixture, 0u, "name",
                   value_bytes(ORM_VALUE_TEXT, text, 1u));
    set_predicate(&fixture, 0u, "id", ORM_COMPARE_EQUAL, value_sint(1));
    check_kind(&fixture, ORM_DRIVER_PLAN_UPDATE, ORM_QUERY_UPDATE);

    reset_fixture(&fixture, ORM_DRIVER_PLAN_DELETE);
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.predicate_count = 1u;
    set_predicate(&fixture, 0u, "id", ORM_COMPARE_EQUAL, value_sint(1));
    check_kind(&fixture, ORM_DRIVER_PLAN_DELETE, ORM_QUERY_DELETE);

    reset_fixture(&fixture, ORM_DRIVER_PLAN_RAW_SQL);
    fixture.meta.raw_sql = (orm_driver_bytes_v1){"select ?1", 9u};
    fixture.meta.raw_parameter_count = 1u;
    fixture.parameters[0] = value_sint(1);
    check_kind(&fixture, ORM_DRIVER_PLAN_RAW_SQL, ORM_QUERY_RAW);
  }

  it("copies all public value kinds and raw parameter bytes") {
    bridge_fixture fixture;
    reset_fixture(&fixture, ORM_DRIVER_PLAN_INSERT);
    char text[] = "hello";
    unsigned char blob[] = {0u, 1u, 2u, 3u};
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.assignment_count = 7u;
    set_assignment(&fixture, 0u, "n", value_null());
    set_assignment(&fixture, 1u, "i", value_sint(-7));
    set_assignment(&fixture, 2u, "u", value_uint(UINT64_C(9)));
    set_assignment(&fixture, 3u, "r", value_real(2.5));
    set_assignment(&fixture, 4u, "b", value_bool(1u));
    set_assignment(&fixture, 5u, "t",
                   value_bytes(ORM_VALUE_TEXT, text, strlen(text)));
    set_assignment(&fixture, 6u, "x",
                   value_bytes(ORM_VALUE_BLOB, blob, sizeof(blob)));

    orm_driver_limits_v1 lim = limits();
    orm_driver_plan_view_v1 v = view(&fixture);
    orm_query_plan plan;
    orm_error_t error;
    check_equal(orm_driver_backend_plan_materialize(
                    &v, &lim, &plan, &error),
                ORM_STATUS_OK);
    check_equal(vec_size(&plan.assignments), (size_t)7u);
    const orm_assignment *a =
        (const orm_assignment *)vec_at_const(&plan.assignments, 5u);
    const orm_assignment *x =
        (const orm_assignment *)vec_at_const(&plan.assignments, 6u);
    check_not_null(a);
    check_not_null(x);
    check_equal(a->value.kind, ORM_VALUE_TEXT);
    check_equal(strcmp(a->value.bytes, "hello"), 0);
    check_equal(x->value.kind, ORM_VALUE_BLOB);
    check_equal(tstr_len(x->value.bytes), sizeof(blob));
    check_equal(memcmp(x->value.bytes, blob, sizeof(blob)), 0);
    check_equal(plan.parameter_bytes, strlen(text) + sizeof(blob));

    text[0] = 'X';
    blob[0] = 9u;
    check_equal(strcmp(a->value.bytes, "hello"), 0);
    check_equal(((const unsigned char *)x->value.bytes)[0], 0u);
    orm_driver_backend_plan_destroy(&plan);
  }

  it("rejects short tables before invoking host callbacks") {
    bridge_fixture fixture;
    reset_fixture(&fixture, ORM_DRIVER_PLAN_SELECT);
    fixture.meta.table = (orm_driver_bytes_v1){"items", 5u};
    fixture.meta.flags = ORM_DRIVER_PLAN_SELECT_ALL;
    orm_driver_limits_v1 lim = limits();
    orm_driver_plan_view_v1 v = view(&fixture);
    orm_query_plan plan;
    orm_error_t error;

    v.metadata.bytes = ORM_DRIVER_HEADER_BYTES;
    check_equal(orm_driver_backend_plan_materialize(
                    &v, &lim, &plan, &error),
                ORM_STATUS_ABI_MISMATCH);
    check_equal(fixture.describe_calls, 0u);
    check_equal(vec_size(&plan.columns), (size_t)0u);
  }

  it("rejects metadata counts and parameter bytes before retaining host views") {
    bridge_fixture fixture;
    reset_fixture(&fixture, ORM_DRIVER_PLAN_RAW_SQL);
    char payload[] = "0123456789";
    fixture.meta.raw_sql = (orm_driver_bytes_v1){"select ?1", 9u};
    fixture.meta.raw_parameter_count = 17u;

    orm_driver_limits_v1 lim = limits();
    orm_driver_plan_view_v1 v = view(&fixture);
    orm_query_plan plan;
    orm_error_t error;
    check_equal(orm_driver_backend_plan_materialize(
                    &v, &lim, &plan, &error),
                ORM_STATUS_ABI_MISMATCH);
    check_equal(fixture.parameter_calls, 0u);

    fixture.meta.raw_parameter_count = 1u;
    fixture.parameters[0] =
        value_bytes(ORM_VALUE_BLOB, payload, sizeof(payload) - 1u);
    lim.max_parameter_bytes = 4u;
    check_equal(orm_driver_backend_plan_materialize(
                    &v, &lim, &plan, &error),
                ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(fixture.parameter_calls, 1u);
    check_equal(vec_size(&plan.raw_parameters), (size_t)0u);
  }
}
