#include "orm_internal.h"
#include "orm_mysql_render.h"
#include "../../../tests/support/orm_comparison_cases.h"

#include <tinytest.h>

#include <string.h>

static orm_limits mysql_dialect_limits(void) {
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

spec("MySQL local structured dialect") {
  it("quotes every DISTINCT order key and paginates after the complete list") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, VSTR_LIT("order"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_distinct(&plan, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_column(&plan, VSTR_LIT("order.key"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_set_order(&plan, VSTR_LIT("order.key"), ORM_ORDER_DESCENDING, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_then_by(&plan, VSTR_LIT("order.id"), ORM_ORDER_ASCENDING, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_mysql_render_plan(&plan, &limits, &sql, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_plan_add_column(&plan, VSTR_LIT("order.id"), &limits, &error), ORM_STATUS_OK);
    plan.has_limit = true;
    plan.limit = 3;
    check_equal(orm_mysql_render_plan(&plan, &limits, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select distinct `order`.`key`, `order`.`id` from `order`"
        " order by `order`.`key` desc, `order`.`id` asc limit 3"), 0);
    orm_mysql_rendered_query_destroy(&sql);
    orm_plan_destroy(&plan);
  }

  it("quotes all eight comparisons and preserves pattern bindings across NULL tests") {
    orm_limits limits = mysql_dialect_limits();
    limits.max_parameters = 8u;
    orm_query_plan plan;
    orm_mysql_rendered_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, VSTR_LIT("items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_select_all(&plan, &error), ORM_STATUS_OK);
    check_equal(orm_test_add_comparisons(&plan, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_mysql_render_plan(&plan, &limits, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text,
        "select * from `items` where `n` = ? and `n` != ? and `n` < ? and `n` <= ? and `n` > ?"
        " and `n` >= ? and `n` is not null and (`label` is null or (`label` like ? and `label` not like ?))"), 0);
    orm_test_check_comparison_parameters(sql.parameters, sql.parameter_count);
    orm_mysql_rendered_query_destroy(&sql);
    orm_plan_destroy(&plan);
  }

  it("quotes distinct and extremum arguments in both projections and HAVING") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("order"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_having(&plan, ORM_AGG_COUNT_DISTINCT, orm_view("order.key"),
                                ORM_COMPARE_GREATER, orm_i64(1), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_having(&plan, ORM_AGG_MAX_DOUBLE, orm_view("order.cost"),
                                ORM_COMPARE_LESS_EQUAL, orm_f64(9.5), &limits, &error), ORM_STATUS_OK);
    const orm_projection_t fields[] = {
        {orm_view("order.key"), orm_view("keys")}, {orm_view("order.id"), orm_view("iLo")},
        {orm_view("order.id"), orm_view("iHi")}, {orm_view("order.cost"), orm_view("fLo")},
        {orm_view("order.cost"), orm_view("fHi")}};
    const orm_aggregate_t functions[] = {ORM_AGG_COUNT_DISTINCT, ORM_AGG_MIN_INT64,
        ORM_AGG_MAX_INT64, ORM_AGG_MIN_DOUBLE, ORM_AGG_MAX_DOUBLE};
    check_equal(orm_plan_project_aggregates(&plan, fields, functions, 5, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_mysql_render_plan(&plan, &limits, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select count(distinct `order`.`key`) as `keys`, "
        "min(`order`.`id`) as `iLo`, max(`order`.`id`) as `iHi`, "
        "min(`order`.`cost`) as `fLo`, max(`order`.`cost`) as `fHi` from `order`"
        " having count(distinct `order`.`key`) > ? and max(`order`.`cost`) <= ?"), 0);
    check_equal(sql.parameter_count, 2u);
    check_equal(sql.parameters[0]->data.int64_value, INT64_C(1));
    check_true(sql.parameters[1]->data.double_value == 9.5);
    orm_mysql_rendered_query_destroy(&sql);
    orm_plan_destroy(&plan);
  }

  it("quotes aggregate arguments and allocates both WHERE and HAVING parameters") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("order"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_group_by(&plan, orm_view("order.key"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_having(&plan, ORM_AGG_COUNT_ALL, (vstr){0}, ORM_COMPARE_GREATER,
                                orm_i64(3), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan, orm_view("order.n"), ORM_COMPARE_GREATER,
                                       orm_i64(1), &limits, &error), ORM_STATUS_OK);
    const orm_projection_t fields[] = {
        {orm_view("order.key"), orm_view("groupId")}, {orm_view("order.n"), orm_view("sumN")},
        {orm_view("order.n"), orm_view("avgN")}, {orm_view("order.n"), orm_view("countN")}};
    const orm_aggregate_t functions[] = {ORM_AGG_NONE, ORM_AGG_SUM_INT64, ORM_AGG_AVG, ORM_AGG_COUNT};
    check_equal(orm_plan_project_aggregates(&plan, fields, functions, 4, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_mysql_render_plan(&plan, &limits, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select `order`.`key` as `groupId`, sum(`order`.`n`) as `sumN`, "
        "avg(`order`.`n` + 0e0) as `avgN`, count(`order`.`n`) as `countN` from `order`"
        " where `order`.`n` > ? group by `order`.`key` having count(*) > ?"), 0);
    check_equal(sql.parameter_count, 2u);
    check_equal(sql.parameters[0]->data.int64_value, INT64_C(1));
    check_equal(sql.parameters[1]->data.int64_value, INT64_C(3));
    orm_mysql_rendered_query_destroy(&sql);
    limits.max_parameters = 1;
    check_equal(orm_mysql_render_plan(&plan, &limits, &sql, &error), ORM_STATUS_LIMIT_EXCEEDED);
    check_null(sql.parameters);
    orm_plan_destroy(&plan);
  }

  it("quotes each JOIN component and preserves DTO alias case") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("app.items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_join(&plan, ORM_JOIN_LEFT, orm_view("app.select"), orm_view("app.items.ref"),
                              orm_view("key"), &limits, &error), ORM_STATUS_OK);
    const orm_projection_t field = {orm_view("app.select.key"), orm_view("itemId")};
    check_equal(orm_plan_project(&plan, &field, 1u, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan, orm_view("app.items.id"), ORM_COMPARE_EQUAL,
                                       orm_i64(7), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_mysql_render_plan(&plan, &limits, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select `app`.`select`.`key` as `itemId` from `app`.`items`"
                                 " left join `app`.`select` on `app`.`items`.`ref` = `app`.`select`.`key`"
                                 " where `app`.`items`.`id` = ?"), 0);
    check_equal(sql.parameter_count, 1u);
    check_equal(sql.parameters[0]->data.int64_value, INT64_C(7));
    orm_mysql_rendered_query_destroy(&sql);
    orm_plan_destroy(&plan);
  }

  it("preserves grouped predicates, quoted identifiers and parameter order") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query sql;
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("items"), &limits, &error), ORM_STATUS_OK);
    check_equal(orm_plan_select_all(&plan, &error), ORM_STATUS_OK);
    const orm_condition_t terms[] = {
        {orm_view("a"), ORM_COMPARE_GREATER, orm_i64(2), {0, 1, 0}},
        {orm_view("b"), ORM_COMPARE_EQUAL, orm_null(), {1, 0, 1}},
        {orm_view("c"), ORM_COMPARE_LESS, orm_i64(9), {0, 0, 0}}};
    check_equal(orm_plan_add_conditions(&plan, terms, 3, &limits, &error), ORM_STATUS_OK);
    check_equal(orm_mysql_render_plan(&plan, &limits, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "select * from `items` where (`a` > ? or `b` is null) and `c` < ?"), 0);
    check_equal(sql.parameter_count, 2u);
    check_equal(sql.parameters[0]->data.int64_value, INT64_C(2));
    check_equal(sql.parameters[1]->data.int64_value, INT64_C(9));
    orm_mysql_rendered_query_destroy(&sql);
    orm_plan_destroy(&plan);
  }

  it("quotes keyword names and each qualified identifier component") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan; orm_mysql_rendered_query rendered; orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan,ORM_QUERY_SELECT,vstr_from_cstr("app.select"),&limits,&error),ORM_STATUS_OK);
    check_equal(orm_plan_add_column(&plan,vstr_from_cstr("select.true"),&limits,&error),ORM_STATUS_OK);
    check_equal(orm_plan_add_predicate(&plan,vstr_from_cstr("null"),ORM_COMPARE_EQUAL,orm_i64(42),&limits,&error),ORM_STATUS_OK);
    check_equal(orm_mysql_render_plan(&plan,&limits,&rendered,&error),ORM_STATUS_OK);
    check_equal(strcmp(rendered.text,"select `select`.`true` from `app`.`select` where `null` = ?"),0);
    check_equal(rendered.parameter_count,1u);
    check_equal(rendered.parameters[0]->data.int64_value,42);
    orm_mysql_rendered_query_destroy(&rendered);
    limits.max_query_bytes=1;
    check_equal(orm_mysql_render_plan(&plan,&limits,&rendered,&error),ORM_STATUS_LIMIT_EXCEEDED);
    check_null(rendered.text); check_null(rendered.parameters); check_equal(rendered.parameter_count,0u);
    orm_plan_destroy(&plan);
  }
  it("renders SELECT with native positional markers and MySQL offset syntax") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query rendered;
    orm_error_t error;

    orm_error_init(&error);
    check_equal(
        orm_plan_init(
            &plan, ORM_QUERY_SELECT,
            vstr_from_cstr("people"), &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_column(
            &plan, vstr_from_cstr("id"), &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_column(
            &plan, vstr_from_cstr("score"), &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_predicate(
            &plan, vstr_from_cstr("score"),
            ORM_COMPARE_GREATER_EQUAL, orm_i64(10),
            &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_predicate(
            &plan, vstr_from_cstr("deleted"),
            ORM_COMPARE_EQUAL, orm_null(),
            &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_set_order(
            &plan, vstr_from_cstr("id"),
            ORM_ORDER_DESCENDING, &limits, &error),
        ORM_STATUS_OK);
    plan.has_offset = true;
    plan.offset = UINT64_MAX;

    memset(&rendered, 0, sizeof(rendered));
    check_equal(
        orm_mysql_render_plan(
            &plan, &limits, &rendered, &error),
        ORM_STATUS_OK);
    check_equal(
        strcmp(
            rendered.text,
            "select `id`, `score` from `people` where `score` >= ? and "
            "`deleted` is null order by `id` desc "
            "limit 18446744073709551615 offset 18446744073709551615"),
        0);
    check_equal(rendered.parameter_count, (size_t)1u);
    check_not_null(rendered.parameters[0]);
    check_equal(
        rendered.parameters[0]->kind, ORM_VALUE_INT64);
    check_equal(
        rendered.parameters[0]->data.int64_value,
        INT64_C(10));

    orm_mysql_rendered_query_destroy(&rendered);
    orm_plan_destroy(&plan);
  }

  it("renders INSERT and omits null from binary parameter order") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query rendered;
    orm_error_t error;

    orm_error_init(&error);
    check_equal(
        orm_plan_init(
            &plan, ORM_QUERY_INSERT,
            vstr_from_cstr("people"), &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_assignment(
            &plan, vstr_from_cstr("id"), orm_i64(7),
            &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_assignment(
            &plan, vstr_from_cstr("name"), orm_text("Alice"),
            &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_assignment(
            &plan, vstr_from_cstr("deleted"), orm_null(),
            &limits, &error),
        ORM_STATUS_OK);

    memset(&rendered, 0, sizeof(rendered));
    check_equal(
        orm_mysql_render_plan(
            &plan, &limits, &rendered, &error),
        ORM_STATUS_OK);
    check_equal(
        strcmp(
            rendered.text,
            "insert into `people` (`id`, `name`, `deleted`) "
            "values (?, ?, null)"),
        0);
    check_equal(rendered.parameter_count, (size_t)2u);
    check_equal(
        rendered.parameters[0]->data.int64_value,
        INT64_C(7));
    check_equal(
        strcmp(rendered.parameters[1]->bytes, "Alice"),
        0);

    orm_mysql_rendered_query_destroy(&rendered);
    orm_plan_destroy(&plan);
  }

  it("preserves UPDATE assignment then predicate parameter order") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query rendered;
    orm_error_t error;

    orm_error_init(&error);
    check_equal(
        orm_plan_init(
            &plan, ORM_QUERY_UPDATE,
            vstr_from_cstr("people"), &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_assignment(
            &plan, vstr_from_cstr("score"), orm_i64(19),
            &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_assignment(
            &plan, vstr_from_cstr("name"), orm_text("beta"),
            &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_predicate(
            &plan, vstr_from_cstr("id"),
            ORM_COMPARE_EQUAL, orm_i64(7),
            &limits, &error),
        ORM_STATUS_OK);

    memset(&rendered, 0, sizeof(rendered));
    check_equal(
        orm_mysql_render_plan(
            &plan, &limits, &rendered, &error),
        ORM_STATUS_OK);
    check_equal(
        strcmp(
            rendered.text,
            "update `people` set `score` = ?, `name` = ? where `id` = ?"),
        0);
    check_equal(rendered.parameter_count, (size_t)3u);
    check_equal(
        rendered.parameters[0]->data.int64_value,
        INT64_C(19));
    check_equal(
        strcmp(rendered.parameters[1]->bytes, "beta"),
        0);
    check_equal(
        rendered.parameters[2]->data.int64_value,
        INT64_C(7));

    orm_mysql_rendered_query_destroy(&rendered);
    orm_plan_destroy(&plan);
  }

  it("quotes both sides of arithmetic assignments and binds the guard last") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query sql = {0};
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
    check_equal(orm_mysql_render_plan(&plan, &limits, &sql, &error), ORM_STATUS_OK);
    check_equal(strcmp(sql.text, "update `items` set `n` = `n` - ?, `label` = null, "
                                 "`x` = `x` + ? where `n` >= ?"), 0);
    check_equal(sql.parameter_count, (size_t)3);
    check_equal(sql.parameters[0]->data.int64_value, INT64_C(4));
    check_true(sql.parameters[1]->data.double_value == 2.5);
    check_equal(sql.parameters[2]->data.int64_value, INT64_C(7));
    orm_mysql_rendered_query_destroy(&sql);
    orm_plan_destroy(&plan);
  }

  it("renders DELETE predicates through prepared parameters") {
    orm_limits limits = mysql_dialect_limits();
    orm_query_plan plan;
    orm_mysql_rendered_query rendered;
    orm_error_t error;

    orm_error_init(&error);
    check_equal(
        orm_plan_init(
            &plan, ORM_QUERY_DELETE,
            vstr_from_cstr("people"), &limits, &error),
        ORM_STATUS_OK);
    check_equal(
        orm_plan_add_predicate(
            &plan, vstr_from_cstr("id"),
            ORM_COMPARE_EQUAL, orm_i64(9),
            &limits, &error),
        ORM_STATUS_OK);

    memset(&rendered, 0, sizeof(rendered));
    check_equal(
        orm_mysql_render_plan(
            &plan, &limits, &rendered, &error),
        ORM_STATUS_OK);
    check_equal(
        strcmp(rendered.text, "delete from `people` where `id` = ?"),
        0);
    check_equal(rendered.parameter_count, (size_t)1u);
    check_equal(
        rendered.parameters[0]->data.int64_value,
        INT64_C(9));

    orm_mysql_rendered_query_destroy(&rendered);
    orm_plan_destroy(&plan);
  }
}
