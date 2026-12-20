#include "orm_internal.h"
#include "orm_sql_render.h"
#include "../support/orm_comparison_cases.h"

#include <tinytest.h>

#include <string.h>

static orm_limits orm_sql_test_limits(void) {
  orm_limits limits = {0};
  limits.max_parameters = 16u;
  limits.max_columns = 16u;
  limits.max_predicates = 16u;
  limits.max_assignments = 16u;
  limits.max_query_bytes = 1024u;
  limits.max_parameter_bytes = 1024u;
  limits.max_result_rows = 128u;
  limits.max_result_bytes = 4096u;
  return limits;
}

spec("ORM pure C SQL renderer") {
  it("keeps a bounded sort list intact across failures and replaces it with order_by") {
    orm_limits limits = orm_sql_test_limits();
    limits.max_columns = 2;
    orm_query_plan plan;
    orm_sql_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, VSTR_LIT("items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_distinct(&plan, &error), ORM_STATUS_OK);
    check_equal(orm_plan_then_by(&plan, VSTR_LIT("id"), ORM_ORDER_ASCENDING, &limits, &error),
                ORM_STATUS_INVALID_STATE);
    check_equal(orm_plan_set_order(&plan, VSTR_LIT("score"), ORM_ORDER_DESCENDING, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_then_by(&plan, VSTR_LIT("SCORE"), ORM_ORDER_ASCENDING, &limits, &error),
                ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_then_by(&plan, VSTR_LIT("id"), ORM_ORDER_ASCENDING, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_then_by(&plan, VSTR_LIT("x"), ORM_ORDER_DESCENDING, &limits, &error),
                ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(orm_plan_set_order(&plan, VSTR_LIT("bad name"), ORM_ORDER_ASCENDING, &limits, &error),
                ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_add_column(&plan, VSTR_LIT("score"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_SQLITE, &sql, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_add_column(&plan, VSTR_LIT("id"), &limits, &error), ORM_STATUS_OK);
    plan.has_limit = plan.has_offset = true;
    plan.limit = 2;
    plan.offset = 1;
    for (size_t i = 0; i < 2; ++i) {
      check_equal(orm_sql_render(&plan, &limits, i ? ORM_SQL_POSTGRES : ORM_SQL_SQLITE,
                                 &sql, &error), ORM_STATUS_OK);
      check_equal(strcmp(sql.text, "select distinct score, id from items order by score desc, id asc limit 2 offset 1"), 0);
      orm_sql_query_destroy(&sql);
    }
    check_equal(orm_plan_set_order(&plan, VSTR_LIT("id"), ORM_ORDER_DESCENDING, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_select_all(&plan, &error), ORM_STATUS_OK);
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_SQLITE, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select distinct * from items order by id desc limit 2 offset 1"), 0);
    orm_sql_query_destroy(&sql);
    limits.max_query_bytes = 40;
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_SQLITE, &sql, &error), ORM_STATUS_LIMIT_EXCEEDED);
    orm_plan_destroy(&plan);
  }

  it("renders all eight comparisons and both NULL tests with contiguous placeholders") {
    orm_limits limits = orm_sql_test_limits();
    limits.max_parameters = 8u;
    orm_query_plan plan;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, VSTR_LIT("items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_select_all(&plan, &error), ORM_STATUS_OK);
    check_equal(orm_test_add_comparisons(&plan, &limits, &error), ORM_STATUS_OK);
    const char *expected[] = {
        "select * from items where n = ?1 and n != ?2 and n < ?3 and n <= ?4 and n > ?5 and n >= ?6"
        " and n is not null and (label is null or (label like ?7 and label not like ?8))",
        "select * from items where n = $1 and n != $2 and n < $3 and n <= $4 and n > $5 and n >= $6"
        " and n is not null and (label is null or (label like $7 and label not like $8))"};
    for (size_t i = 0; i < 2; ++i) {
      orm_sql_query sql;
      check_equal(orm_sql_render(&plan, &limits, i ? ORM_SQL_POSTGRES : ORM_SQL_SQLITE,
                                 &sql, &error), ORM_STATUS_OK);
      check_equal(strcmp(sql.text, expected[i]), 0);
      orm_test_check_comparison_parameters(vec_at_const(&sql.parameters, 0), vec_size(&sql.parameters));
      orm_sql_query_destroy(&sql);
    }
    orm_plan_destroy(&plan);
  }

  it("binds WHERE before HAVING and renders bounded grouped aggregate projections") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_sql_query sql;
    orm_error_t error;
    orm_error_init(&error);
    limits.max_predicates = 3;
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("items"), &limits, &error), ORM_STATUS_OK);
    char key[] = "items.owner";
    check_equal(orm_plan_group_by(&plan, orm_view(key), &limits, &error), ORM_STATUS_OK);
    key[0] = 'X';
    check_equal(orm_plan_group_by(&plan, orm_view("items.kind"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_having(&plan, ORM_AGG_COUNT_ALL, (vstr){0}, ORM_COMPARE_GREATER,
                                orm_i64(2), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_having(&plan, ORM_AGG_AVG, orm_view("items.n"), ORM_COMPARE_LESS,
                                orm_f64(7.5), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan, orm_view("items.n"), ORM_COMPARE_GREATER,
                                       orm_i64(0), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_join(&plan, ORM_JOIN_INNER, orm_view("people"), orm_view("items.owner"),
                              orm_view("id"), &limits, &error), ORM_STATUS_LIMIT_EXCEEDED);
    const orm_projection_t fields[] = {
        {orm_view("items.owner"), orm_view("owner")}, {{0}, orm_view("rows")},
        {orm_view("items.n"), orm_view("sumN")}, {orm_view("items.n"), orm_view("mean")}};
    const orm_aggregate_t functions[] = {ORM_AGG_NONE, ORM_AGG_COUNT_ALL, ORM_AGG_SUM_INT64, ORM_AGG_AVG};
    check_equal(orm_plan_project_aggregates(&plan, fields, functions, 4, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_set_order(&plan, orm_view("items.n"), ORM_ORDER_ASCENDING,
                                   &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_set_order(&plan, orm_view("items.kind"), ORM_ORDER_DESCENDING,
                                   &limits, &error), ORM_STATUS_OK);
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select items.owner as \"owner\", count(*) as \"rows\", "
        "cast(sum(items.n) as bigint) as \"sumN\", cast(avg(items.n) as double precision) as \"mean\""
        " from items where items.n > $1 group by items.owner, items.kind having count(*) > $2"
        " and cast(avg(items.n) as double precision) < $3 order by items.kind desc"), 0);
    check_equal(vec_size(&sql.parameters), (size_t)3);
    const orm_owned_value *const *p = vec_at_const(&sql.parameters, 0);
    check_equal(p[0]->data.int64_value, INT64_C(0));
    check_equal(p[1]->data.int64_value, INT64_C(2));
    check_true(p[2]->data.double_value == 7.5);
    orm_sql_query_destroy(&sql);
    limits.max_parameters = 2;
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_SQLITE, &sql, &error), ORM_STATUS_LIMIT_EXCEEDED);
    check_null(sql.text);
    check_equal(orm_plan_select_all(&plan, &error), ORM_STATUS_OK);
    check_false(orm_plan_aggregated(&plan));
    check_equal(vec_size(&plan.predicates), (size_t)1);
    orm_plan_destroy(&plan);
  }

  it("renders typed extrema and distinct counts in projections and HAVING") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_sql_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_having(&plan, ORM_AGG_COUNT_DISTINCT, orm_view("items.k"), ORM_COMPARE_GREATER,
                                orm_i64(1), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_having(&plan, ORM_AGG_MIN_DOUBLE, orm_view("items.x"), ORM_COMPARE_LESS,
                                orm_f64(2.5), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan, orm_view("items.n"), ORM_COMPARE_GREATER,
                                       orm_i64(-3), &limits, &error), ORM_STATUS_OK);
    const orm_projection_t fields[] = {
        {orm_view("items.k"), orm_view("keys")}, {orm_view("items.n"), orm_view("iLo")},
        {orm_view("items.n"), orm_view("iHi")}, {orm_view("items.x"), orm_view("fLo")},
        {orm_view("items.x"), orm_view("fHi")}};
    const orm_aggregate_t functions[] = {ORM_AGG_COUNT_DISTINCT, ORM_AGG_MIN_INT64,
        ORM_AGG_MAX_INT64, ORM_AGG_MIN_DOUBLE, ORM_AGG_MAX_DOUBLE};
    check_equal(orm_plan_project_aggregates(&plan, fields, functions, 5, &limits, &error), ORM_STATUS_OK);
    const char *expected[] = {
        "select count(distinct items.k) as \"keys\", min(items.n) as \"iLo\", max(items.n) as \"iHi\", "
        "min(items.x) as \"fLo\", max(items.x) as \"fHi\" from items where items.n > ?1 "
        "having count(distinct items.k) > ?2 and min(items.x) < ?3",
        "select count(distinct items.k) as \"keys\", cast(min(items.n) as bigint) as \"iLo\", "
        "cast(max(items.n) as bigint) as \"iHi\", cast(min(items.x) as double precision) as \"fLo\", "
        "cast(max(items.x) as double precision) as \"fHi\" from items where items.n > $1 "
        "having count(distinct items.k) > $2 and cast(min(items.x) as double precision) < $3"};
    for (size_t i = 0; i < 2; ++i) {
      check_equal(orm_sql_render(&plan, &limits, i ? ORM_SQL_POSTGRES : ORM_SQL_SQLITE,
                                 &sql, &error), ORM_STATUS_OK);
      check_equal(strcmp(sql.text, expected[i]), 0);
      check_equal(vec_size(&sql.parameters), (size_t)3);
      const orm_owned_value *const *p = vec_at_const(&sql.parameters, 0);
      check_equal(p[0]->data.int64_value, INT64_C(-3));
      check_equal(p[1]->data.int64_value, INT64_C(1));
      check_true(p[2]->data.double_value == 2.5);
      orm_sql_query_destroy(&sql);
    }
    orm_plan_destroy(&plan);
  }

  it("rejects malformed aggregates and never leaves half a projection") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("items"), &limits, &error), ORM_STATUS_OK);
    const orm_projection_t fields[] = {{orm_view("id"), orm_view("id")}, {orm_view("x"), orm_view("n")}};
    orm_aggregate_t functions[] = {ORM_AGG_NONE, ORM_AGG_COUNT};
    check_equal(orm_plan_project_aggregates(&plan, fields, functions, 2, &limits, &error),
                ORM_STATUS_INVALID_ARGUMENT);
    check_equal(vec_size(&plan.columns), (size_t)0);
    check_equal(orm_plan_group_by(&plan, orm_view("id"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_group_by(&plan, orm_view("ID"), &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_having(&plan, ORM_AGG_COUNT, orm_view("x"), ORM_COMPARE_LIKE,
                                orm_i64(1), &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_having(&plan, ORM_AGG_AVG, orm_view("x"), ORM_COMPARE_EQUAL,
                                orm_text("7"), &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    functions[1] = ORM_AGG_COUNT_ALL;
    check_equal(orm_plan_project_aggregates(&plan, fields, functions, 2, &limits, &error),
                ORM_STATUS_INVALID_ARGUMENT);
    functions[1] = 999;
    check_equal(orm_plan_project_aggregates(&plan, fields, functions, 2, &limits, &error),
                ORM_STATUS_INVALID_ARGUMENT);
    functions[1] = ORM_AGG_COUNT;
    check_equal(orm_plan_project_aggregates(&plan, fields, functions, 2, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_group_by(&plan, orm_view("x"), &limits, &error), ORM_STATUS_INVALID_STATE);
    orm_plan_destroy(&plan);
  }

  it("renders ordered joins and quoted DTO aliases before parameterized filters") {
    orm_limits limits = orm_sql_test_limits();
    limits.max_predicates = 3u;
    orm_query_plan plan;
    orm_sql_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_join(&plan, ORM_JOIN_INNER, orm_view("people"), orm_view("items.owner"),
                              orm_view("id"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_join(&plan, ORM_JOIN_LEFT, orm_view("teams"), orm_view("people.team"),
                              orm_view("id"), &limits, &error), ORM_STATUS_OK);
    char alias[] = "ownerId";
    orm_projection_t fields[] = {{orm_view("people.id"), orm_view(alias)},
                                 {orm_view("teams.id"), orm_view("teamId")}};
    check_equal(orm_plan_project(&plan, fields, 2u, &limits, &error), ORM_STATUS_OK);
    alias[0] = 'X';
    check_equal(orm_plan_add_predicate(&plan, orm_view("people.id"), ORM_COMPARE_EQUAL,
                                       orm_i64(41), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan, orm_view("items.id"), ORM_COMPARE_EQUAL,
                                       orm_i64(1), &limits, &error), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(orm_plan_join(&plan, ORM_JOIN_LEFT, orm_view("other"), orm_view("people.id"),
                              orm_view("id"), &limits, &error), ORM_STATUS_LIMIT_EXCEEDED);
    const char *expected[] = {
        "select people.id as \"ownerId\", teams.id as \"teamId\" from items inner join people"
        " on items.owner = people.id left join teams on people.team = teams.id where people.id = ?1",
        "select people.id as \"ownerId\", teams.id as \"teamId\" from items inner join people"
        " on items.owner = people.id left join teams on people.team = teams.id where people.id = $1"};
    for (size_t i = 0; i < 2; ++i) {
      check_equal(orm_sql_render(&plan, &limits, i ? ORM_SQL_POSTGRES : ORM_SQL_SQLITE,
                                 &sql, &error), ORM_STATUS_OK);
      check_equal(strcmp(sql.text, expected[i]), 0);
      check_equal(vec_size(&sql.parameters), (size_t)1);
      orm_sql_query_destroy(&sql);
    }
    limits.max_query_bytes = 100u;
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &sql, &error), ORM_STATUS_LIMIT_EXCEEDED);
    check_null(sql.text);
    orm_plan_destroy(&plan);
  }

  it("preserves the prior select list on invalid projections and rejects ambiguous joins") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_select_all(&plan, &error), ORM_STATUS_OK);
    orm_projection_t fields[] = {{orm_view("items.id"), orm_view("itemId")},
                                 {orm_view("items.code"), orm_view("ITEMID")}};
    check_equal(orm_plan_project(&plan, fields, 2u, &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    fields[1].alias = orm_view("bad.alias");
    check_equal(orm_plan_project(&plan, fields, 2u, &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_true(plan.select_all);
    check_equal(vec_size(&plan.columns), (size_t)0);
    check_equal(orm_plan_project(&plan, fields, 1u, &limits, &error), ORM_STATUS_OK);
    check_false(plan.select_all);
    check_equal(orm_plan_add_column(&plan, orm_view("id"), &limits, &error), ORM_STATUS_INVALID_STATE);
    check_equal(orm_plan_select_all(&plan, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_column(&plan, orm_view("id"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_project(&plan, fields, 1u, &limits, &error), ORM_STATUS_INVALID_STATE);
    check_equal(orm_plan_join(&plan, ORM_JOIN_LEFT, orm_view("ITEMS"), orm_view("items.id"),
                              orm_view("id"), &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_join(&plan, ORM_JOIN_INNER, orm_view("people"), orm_view("missing.id"),
                              orm_view("id"), &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_join(&plan, ORM_JOIN_LEFT, orm_view("people"), orm_view("items.id"),
                              orm_view("people.id"), &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_join(&plan, -1, orm_view("people"), orm_view("items.id"),
                              orm_view("id"), &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(vec_size(&plan.joins), (size_t)0);
    orm_plan_destroy(&plan);
  }

  it("renders nested grouped conditions and rolls back a failed group atomically") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_sql_query sql;
    orm_error_t error;
    orm_error_init(&error);
    limits.max_parameter_bytes = 4u;
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("people"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_select_all(&plan, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan, orm_view("org"), ORM_COMPARE_EQUAL,
                                       orm_i64(3), &limits, &error), ORM_STATUS_OK);
    orm_condition_t terms[] = {
        {orm_view("a"), ORM_COMPARE_EQUAL, orm_text("A"), {0, 1, 0}},
        {orm_view("b"), ORM_COMPARE_EQUAL, orm_text("long"), {1, 1, 0}},
        {orm_view("c"), ORM_COMPARE_NOT_EQUAL, orm_null(), {1, 0, 2}}};
    check_equal(orm_plan_add_conditions(&plan, terms, 3, &limits, &error), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(vec_size(&plan.predicates), (size_t)1);
    check_equal(plan.parameter_bytes, (size_t)0);
    check_false(plan.has_groups);
    terms[1].value = orm_text("BCD");
    terms[2].group.closes = 1;
    check_equal(orm_plan_add_conditions(&plan, terms, 3, &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    terms[2].group.closes = 3;
    check_equal(orm_plan_add_conditions(&plan, terms, 3, &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    terms[2].group.closes = 2;
    terms[0].group.join_or = 1;
    check_equal(orm_plan_add_conditions(&plan, terms, 3, &limits, &error), ORM_STATUS_INVALID_ARGUMENT);
    terms[0].group.join_or = 0;
    check_equal(orm_plan_add_conditions(&plan, terms, 3, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select * from people where org = $1 and (a = $2 or (b = $3 or c is not null))"), 0);
    check_equal(vec_size(&sql.parameters), (size_t)3);
    orm_sql_query_destroy(&sql);
    orm_plan_destroy(&plan);
  }

  it("renders PostgreSQL SELECT and preserves parameter order") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_sql_query rendered;
    orm_error_t error;
    const orm_owned_value *parameter;

    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT,
                              vstr_from_cstr("person"), &limits, &error),
                ORM_STATUS_OK);
    check_equal(orm_plan_add_column(&plan, vstr_from_cstr("id"), &limits,
                                    &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_column(&plan, vstr_from_cstr("name"), &limits,
                                    &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan, vstr_from_cstr("age"),
                                       ORM_COMPARE_GREATER_EQUAL, orm_i64(18),
                                       &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan, vstr_from_cstr("deleted"),
                                       ORM_COMPARE_EQUAL, orm_null(), &limits,
                                       &error), ORM_STATUS_OK);
    check_equal(orm_plan_set_order(&plan, vstr_from_cstr("name"),
                                   ORM_ORDER_DESCENDING, &limits, &error),
                ORM_STATUS_OK);
    plan.has_limit = true;
    plan.limit = 10u;
    plan.has_offset = true;
    plan.offset = 2u;

    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &rendered,
                               &error), ORM_STATUS_OK);
    check_equal(strcmp(rendered.text,
                       "select id, name from person where age >= $1 and "
                       "deleted is null order by name desc limit 10 offset 2"),
                0);
    check_equal(vec_size(&rendered.parameters), (size_t)1u);
    parameter = *(const orm_owned_value *const *)
        vec_at_const(&rendered.parameters, 0u);
    check_not_null(parameter);
    check_equal(parameter->kind, ORM_VALUE_INT64);
    check_equal(parameter->data.int64_value, (int64_t)18);

    orm_sql_query_destroy(&rendered);
    orm_plan_destroy(&plan);
  }

  it("checks pagination ranges and renders an offset without a limit per dialect") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_sql_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("items"), &limits, &error),
                ORM_STATUS_OK);
    check_equal(orm_plan_select_all(&plan, &error), ORM_STATUS_OK);
    plan.has_offset = true;
    plan.offset = INT64_MAX;
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_SQLITE, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select * from items limit -1 offset 9223372036854775807"), 0);
    orm_sql_query_destroy(&sql);
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select * from items offset 9223372036854775807"), 0);
    orm_sql_query_destroy(&sql);

    const orm_sql_dialect dialects[] = {ORM_SQL_SQLITE, ORM_SQL_POSTGRES};
    for (size_t i = 0; i < sizeof(dialects) / sizeof(dialects[0]); ++i) {
      plan.has_limit = false;
      plan.offset = (uint64_t)INT64_MAX + 1u;
      check_equal(orm_sql_render(&plan, &limits, dialects[i], &sql, &error), ORM_STATUS_OUT_OF_RANGE);
      check_null(sql.text);
      plan.offset = 0;
      plan.has_limit = true;
      plan.limit = UINT64_MAX;
      check_equal(orm_sql_render(&plan, &limits, dialects[i], &sql, &error), ORM_STATUS_OUT_OF_RANGE);
      check_null(sql.text);
      plan.limit = 0;
      check_equal(orm_sql_render(&plan, &limits, dialects[i], &sql, &error), ORM_STATUS_OK);
      check_equal(strcmp(sql.text, "select * from items limit 0 offset 0"), 0);
      orm_sql_query_destroy(&sql);
    }
    orm_plan_destroy(&plan);
  }

  it("renders SQLite and PostgreSQL INSERT nulls without consuming placeholders") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_sql_query rendered;
    orm_error_t error;

    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_INSERT,
                              vstr_from_cstr("person"), &limits, &error),
                ORM_STATUS_OK);
    check_equal(orm_plan_add_assignment(&plan, vstr_from_cstr("name"),
                                        orm_text("Alice"), &limits, &error),
                ORM_STATUS_OK);
    check_equal(orm_plan_add_assignment(&plan, vstr_from_cstr("deleted"),
                                        orm_null(), &limits, &error),
                ORM_STATUS_OK);

    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_SQLITE, &rendered,
                               &error), ORM_STATUS_OK);
    check_equal(strcmp(rendered.text,
                       "insert into person (name, deleted) values (?1, null)"),
                0);
    check_equal(vec_size(&rendered.parameters), (size_t)1u);
    orm_sql_query_destroy(&rendered);
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &rendered, &error), ORM_STATUS_OK);
    check_equal(strcmp(rendered.text, "insert into person (name, deleted) values ($1, null)"), 0);
    check_equal(vec_size(&rendered.parameters), (size_t)1u);

    orm_sql_query_destroy(&rendered);
    orm_plan_destroy(&plan);
  }

  it("binds UPDATE assignments before filters and starts DELETE filters at parameter one") {
    const struct {
      orm_query_kind kind;
      orm_sql_dialect dialect;
      const char *sql;
    } cases[] = {
        {ORM_QUERY_UPDATE, ORM_SQL_SQLITE,
         "update items set n = ?1, label = null where deleted is null and id = ?2"},
        {ORM_QUERY_UPDATE, ORM_SQL_POSTGRES,
         "update items set n = $1, label = null where deleted is null and id = $2"},
        {ORM_QUERY_DELETE, ORM_SQL_SQLITE, "delete from items where deleted is null and id = ?1"},
        {ORM_QUERY_DELETE, ORM_SQL_POSTGRES, "delete from items where deleted is null and id = $1"}};
    orm_limits limits = orm_sql_test_limits();
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      orm_query_plan plan;
      orm_sql_query sql;
      orm_error_t error;
      orm_error_init(&error);
      check_equal(orm_plan_init(&plan, cases[i].kind, VSTR_LIT("items"), &limits, &error), ORM_STATUS_OK);
      check_equal(orm_plan_add_predicate(&plan, VSTR_LIT("deleted"), ORM_COMPARE_EQUAL,
                                         orm_null(), &limits, &error), ORM_STATUS_OK);
      check_equal(orm_plan_add_predicate(&plan, VSTR_LIT("id"), ORM_COMPARE_EQUAL,
                                         orm_i64(7), &limits, &error), ORM_STATUS_OK);
      const bool update = cases[i].kind == ORM_QUERY_UPDATE;
      if (update) {
        check_equal(orm_plan_add_assignment(&plan, VSTR_LIT("n"), orm_i64(42), &limits, &error), ORM_STATUS_OK);
        check_equal(orm_plan_add_assignment(&plan, VSTR_LIT("label"), orm_null(), &limits, &error), ORM_STATUS_OK);
      }
      check_equal(orm_sql_render(&plan, &limits, cases[i].dialect, &sql, &error), ORM_STATUS_OK);
      check_equal(strcmp(sql.text, cases[i].sql), 0);
      check_equal(vec_size(&sql.parameters), update ? (size_t)2 : (size_t)1);
      const orm_owned_value *const *args = vec_at_const(&sql.parameters, 0);
      if (update) check_equal(args[0]->data.int64_value, INT64_C(42));
      check_equal(args[update ? 1 : 0]->data.int64_value, INT64_C(7));
      orm_sql_query_destroy(&sql);
      orm_plan_destroy(&plan);
    }
  }

  it("keeps the plain assignment layout and byte budget after a failed adjustment") {
    orm_limits limits = orm_sql_test_limits();
    limits.max_assignments = 1;
    limits.max_parameter_bytes = 4;
    orm_query_plan plan;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_UPDATE, VSTR_LIT("items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_adjust(&plan, VSTR_LIT("n"), ORM_ASSIGN_ADD, orm_text("nope"),
                                &limits, &error), ORM_STATUS_TYPE_ERROR);
    check_equal(orm_plan_add_assignment(&plan, VSTR_LIT("name"), orm_text("item"), &limits, &error),
                ORM_STATUS_OK);
    check_equal(orm_plan_adjust(&plan, VSTR_LIT("n"), ORM_ASSIGN_ADD, orm_i64(1),
                                &limits, &error), ORM_STATUS_LIMIT_EXCEEDED);
    check_false(plan.has_adjustments);
    check_equal(vec_size(&plan.assignments), (size_t)1);
    check_equal(plan.parameter_bytes, (size_t)4);
    orm_plan_destroy(&plan);
  }

  it("binds arithmetic amounts before the guard in SQLite and PostgreSQL") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_UPDATE, VSTR_LIT("items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan, VSTR_LIT("n"), ORM_COMPARE_GREATER_EQUAL,
                                       orm_i64(7), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_adjust(&plan, VSTR_LIT("n"), ORM_ASSIGN_SUBTRACT, orm_i64(4),
                                &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_assignment(&plan, VSTR_LIT("label"), orm_null(), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_adjust(&plan, VSTR_LIT("x"), ORM_ASSIGN_ADD, orm_f64(2.5),
                                &limits, &error), ORM_STATUS_OK);
    const struct { orm_sql_dialect dialect; const char *text; } cases[] = {
        {ORM_SQL_SQLITE, "update items set n = n - ?1, label = null, x = x + ?2 where n >= ?3"},
        {ORM_SQL_POSTGRES, "update items set n = n - $1, label = null, x = x + $2 where n >= $3"}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      orm_sql_query sql;
      check_equal(orm_sql_render(&plan, &limits, cases[i].dialect, &sql, &error), ORM_STATUS_OK);
      check_equal(strcmp(sql.text, cases[i].text), 0);
      check_equal(vec_size(&sql.parameters), (size_t)3);
      const orm_owned_value *const *args = vec_at_const(&sql.parameters, 0);
      check_equal(args[0]->data.int64_value, INT64_C(4));
      check_true(args[1]->data.double_value == 2.5);
      check_equal(args[2]->data.int64_value, INT64_C(7));
      orm_sql_query_destroy(&sql);
    }
    limits.max_parameters = 2u;
    orm_sql_query sql;
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &sql, &error), ORM_STATUS_LIMIT_EXCEEDED);
    check_null(sql.text);
    limits.max_parameters = 3;
    limits.max_query_bytes = strlen(cases[0].text) - 1;
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_SQLITE, &sql, &error), ORM_STATUS_LIMIT_EXCEEDED);
    check_null(sql.text);
    orm_plan_destroy(&plan);
  }

  it("rejects SQL metacharacters in structured identifiers") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_error_t error;

    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT,
                              vstr_from_cstr("person;drop_table"), &limits,
                              &error), ORM_STATUS_INVALID_ARGUMENT);
  }

  it("normalizes portable raw placeholders for PostgreSQL only") {
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_sql_query rendered;
    orm_error_t error;

    orm_error_init(&error);
    check_equal(orm_plan_init(
                    &plan, ORM_QUERY_RAW,
                    vstr_from_cstr("select ?1, '?2', \"?3\", $tag$?4$tag$ -- ?5\n"
                                   "/* ?6 /* ?7 */ */ where id=?2"),
                    &limits, &error),
                ORM_STATUS_OK);

    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &rendered, &error),
                ORM_STATUS_OK);
    check_equal(strcmp(rendered.text,
                        "select $1, '?2', \"?3\", $tag$?4$tag$ -- ?5\n"
                        "/* ?6 /* ?7 */ */ where id=$2"),
                0);
    orm_sql_query_destroy(&rendered);

    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_SQLITE, &rendered, &error), ORM_STATUS_OK);
    check_equal(strcmp(rendered.text,
                        "select ?1, '?2', \"?3\", $tag$?4$tag$ -- ?5\n"
                        "/* ?6 /* ?7 */ */ where id=?2"),
                0);

    orm_sql_query_destroy(&rendered);
    orm_plan_destroy(&plan);
  }

  it("uses PostgreSQL standard and escape string backslash rules") {
    static const char standard_sql[] = "select 'x\\', ?1";
    static const char escape_sql[] = "select E'x\\'?1', ?2";
    orm_limits limits = orm_sql_test_limits();
    orm_query_plan plan;
    orm_sql_query rendered;
    orm_error_t error;

    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_RAW,
                              vstr_from_cstr(standard_sql), &limits, &error),
                ORM_STATUS_OK);
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &rendered,
                               &error), ORM_STATUS_OK);
    check_equal(strcmp(rendered.text, "select 'x\\', $1"), 0);
    orm_sql_query_destroy(&rendered);
    orm_plan_destroy(&plan);

    check_equal(orm_plan_init(&plan, ORM_QUERY_RAW,
                              vstr_from_cstr(escape_sql), &limits, &error),
                ORM_STATUS_OK);
    check_equal(orm_sql_render(&plan, &limits, ORM_SQL_POSTGRES, &rendered,
                               &error), ORM_STATUS_OK);
    check_equal(strcmp(rendered.text, "select E'x\\'?1', $2"), 0);
    orm_sql_query_destroy(&rendered);
    orm_plan_destroy(&plan);
  }
}
