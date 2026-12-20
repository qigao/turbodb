#include "cursor.h"
#include "orm_internal.h"

#include <cmeta/data_reflect.h>
#include <tinytest.h>

#include <stdint.h>
#include <string.h>

typedef struct mysql_flag_row { bool v; } mysql_flag_row;
cmeta_reflect_value(mysql_flag_row, "orm.test.MySQLFlag",
    cmeta_data_field(bool, v, &cmeta_data_bool, &cmeta_type_bool)
);

typedef struct fake_source_t {
  const mysql_cursor_source_step_t *steps;
  size_t step_count;
  size_t next_index;
  unsigned cancel_count;
  unsigned destroy_count;
} fake_source_t;

static mysql_cursor_source_step_t fake_next(void *context) {
  fake_source_t *source = (fake_source_t *)context;
  if (source == NULL || source->next_index >= source->step_count)
    return (mysql_cursor_source_step_t)MYSQL_CURSOR_SOURCE_STEP_INIT;
  return source->steps[source->next_index++];
}

static void fake_cancel(void *context) {
  fake_source_t *source = (fake_source_t *)context;
  if (source != NULL)
    ++source->cancel_count;
}

static void fake_destroy(void *context) {
  fake_source_t *source = (fake_source_t *)context;
  if (source != NULL)
    ++source->destroy_count;
}

static const mysql_cursor_source_ops_t fake_ops = {
    sizeof(mysql_cursor_source_ops_t),
    MYSQL_CURSOR_SOURCE_OPS_ABI_VERSION,
    fake_next,
    fake_cancel,
    fake_destroy};

static mysql_column_definition_t one_column(void) {
  static const uint8_t name[] = {'v'};
  mysql_column_definition_t column;
  memset(&column, 0, sizeof(column));
  column.name.data = name;
  column.name.length = sizeof(name);
  column.type = MYSQL_FIELD_TYPE_TINY;
  column.character_set = 63u;
  return column;
}

static mysql_cursor_config_t default_config(void) {
  return (mysql_cursor_config_t)
      MYSQL_CURSOR_CONFIG_INIT(4u, 64u, 4u, 64u, 32u);
}

static void expect_single_sint_row(cserde_reader *reader, int64_t expected) {
  cserde_token token;

  check_equal(cserde_reader_next(reader, &token), CSERDE_OK);
  check_equal(token.kind, CSERDE_MAP_BEGIN);

  check_equal(cserde_reader_next(reader, &token), CSERDE_OK);
  check_equal(token.kind, CSERDE_STRING);
  check_equal(token.value.slice.size, (size_t)1u);
  check_equal(token.value.slice.data[0], (unsigned char)'v');

  check_equal(cserde_reader_next(reader, &token), CSERDE_OK);
  check_equal(token.kind, CSERDE_SINT);
  check_equal(token.value.sint, expected);

  check_equal(cserde_reader_next(reader, &token), CSERDE_OK);
  check_equal(token.kind, CSERDE_MAP_END);
  check_equal(cserde_reader_next(reader, &token), CSERDE_DONE);
}

spec("drivers/mysql incremental Driver cursor") {
  (void)ttest_config__;

  it("checks projected integer SUM decimals after the source plan is destroyed") {
    const uint8_t first[] = {0, 0, 3, '-', '4', '2'};
    const uint8_t overflow[] = "\0\0\x13" "9223372036854775808";
    const mysql_cursor_source_step_t steps[] = {
        {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, first, sizeof(first)},
        {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, overflow, sizeof(overflow) - 1u}};
    fake_source_t fake = {steps, 2u, 0u, 0u, 0u};
    mysql_cursor_source_t source = {&fake_ops, &fake};
    mysql_column_definition_t column = one_column();
    column.type = MYSQL_FIELD_TYPE_NEWDECIMAL;
    mysql_cursor_config_t config = default_config();
    orm_query_plan plan;
    orm_limits limits = {4u, 4u, 4u, 4u, 512u, 64u, 4u, 64u};
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_plan_init(&plan, ORM_QUERY_SELECT, orm_view("items"), &limits, &error), ORM_STATUS_OK);
    const orm_projection_t field = {orm_view("items.amount"), orm_view("v")};
    const orm_aggregate_t function = ORM_AGG_SUM_INT64;
    check_equal(orm_plan_project_aggregates(&plan, &field, &function, 1, &limits, &error), ORM_STATUS_OK);
    config.projection = &plan;
    orm_row_cursor cursor = {0};
    check_equal(mysql_cursor_start(&cursor, &source, &column, 1u, &config, &error), ORM_STATUS_OK);
    orm_plan_destroy(&plan);
    cserde_reader reader = {0};
    orm_row_cursor_step step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_ROW);
    expect_single_sint_row(&reader, -42);
    step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_ERROR);
    check_equal(step.status, ORM_STATUS_OUT_OF_RANGE);
    cursor.ops->destroy(cursor.context);
    check_equal(fake.destroy_count, 1u);
  }

  it("decodes signed and unsigned TINYINT rows through a Boolean publisher") {
    const uint8_t on[] = {0, 0, 1}, off[] = {0, 0, 0}, invalid[] = {0, 0, 2};
    const mysql_cursor_source_step_t steps[] = {
        {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, on, sizeof(on)},
        {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, off, sizeof(off)},
        {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, invalid, sizeof(invalid)}};
    const uint16_t flags[] = {0, MYSQL_COLUMN_FLAG_UNSIGNED};
    for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i) {
      fake_source_t fake = {steps, sizeof(steps) / sizeof(steps[0]), 0u, 0u, 0u};
      mysql_cursor_source_t source = {&fake_ops, &fake};
      mysql_column_definition_t column = one_column();
      column.flags = flags[i];
      mysql_cursor_config_t config = default_config();
      orm_row_cursor cursor = {0};
      orm_error_t error;
      orm_error_init(&error);
      check_equal(mysql_cursor_start(&cursor, &source, &column, 1u, &config, &error),
                  ORM_STATUS_OK);
      orm_row_publisher_config rows = ORM_ROW_PUBLISHER_CONFIG_INIT(
          cmeta_reflected_data(mysql_flag_row), 1u, 1u, 64u, 1u);
      cflow_publisher publisher = {0};
      mysql_flag_row row = {0};
      check_equal(orm_row_publisher_init(&publisher, &cursor, &rows, &error), ORM_STATUS_OK);
      check_equal(cflow_publisher_resume(&publisher, NULL, &row).kind, CFLOW_STEP_VALUE);
      check_true(row.v);
      check_equal(cflow_publisher_resume(&publisher, NULL, &row).kind, CFLOW_STEP_VALUE);
      check_false(row.v);
      check_equal(cflow_publisher_resume(&publisher, NULL, &row).kind, CFLOW_STEP_ERROR);
      cflow_publisher_destroy(&publisher);
      check_equal(fake.destroy_count, 1u);
    }
  }

  it("moves source ownership and emits rows one at a time until DONE") {
    static const uint8_t row1[] = {0x00,0x00,0x01};
    static const uint8_t row2[] = {0x00,0x00,0x02};
    const mysql_cursor_source_step_t steps[] = {
      {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, row1, sizeof(row1)},
      {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, row2, sizeof(row2)},
      MYSQL_CURSOR_SOURCE_STEP_INIT
    };
    fake_source_t fake = {steps, 3u, 0u, 0u, 0u};
    mysql_cursor_source_t source = {&fake_ops, &fake};
    mysql_column_definition_t column = one_column();
    mysql_cursor_config_t config = default_config();
    orm_row_cursor cursor = {0};
    orm_error_t error;
    cserde_reader reader = {0};
    orm_row_cursor_step step;
    uint64_t columns = 0u;

    memset(&error, 0, sizeof(error));
    error.struct_size = (uint32_t)sizeof(error);
    check_equal(mysql_cursor_start(
                    &cursor, &source, &column, 1u, &config, &error),
                ORM_STATUS_OK);
    check_null(source.ops);
    check_null(source.context);
    check_not_null(cursor.ops);
    check_not_null(cursor.context);

    check_equal(cursor.ops->column_count(
                    cursor.context, &columns),
                ORM_STATUS_OK);
    check_equal(columns, UINT64_C(1));

    step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_ROW);
    expect_single_sint_row(&reader, INT64_C(1));

    memset(&reader, 0, sizeof(reader));
    step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_ROW);
    expect_single_sint_row(&reader, INT64_C(2));

    memset(&reader, 0, sizeof(reader));
    step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_DONE);

    cursor.ops->destroy(cursor.context);
    check_equal(fake.destroy_count, 1u);
    check_equal(fake.cancel_count, 0u);
  }

  it("requests cancellation exactly once and destroy still settles the source") {
    const mysql_cursor_source_step_t steps[] = {
      MYSQL_CURSOR_SOURCE_STEP_INIT
    };
    fake_source_t fake = {steps, 1u, 0u, 0u, 0u};
    mysql_cursor_source_t source = {&fake_ops, &fake};
    mysql_column_definition_t column = one_column();
    mysql_cursor_config_t config = default_config();
    orm_row_cursor cursor = {0};
    orm_error_t error;

    memset(&error, 0, sizeof(error));
    error.struct_size = (uint32_t)sizeof(error);
    check_equal(mysql_cursor_start(
                    &cursor, &source, &column, 1u, &config, &error),
                ORM_STATUS_OK);

    cursor.ops->cancel(cursor.context);
    cursor.ops->cancel(cursor.context);
    check_equal(fake.cancel_count, 1u);

    cursor.ops->destroy(cursor.context);
    check_equal(fake.destroy_count, 1u);
  }

  it("propagates source errors and becomes terminal") {
    const mysql_cursor_source_step_t steps[] = {
      {MYSQL_CURSOR_SOURCE_ERROR, MYSQL_SESSION_IO,
       "connection lost", NULL, 0u}
    };
    fake_source_t fake = {steps, 1u, 0u, 0u, 0u};
    mysql_cursor_source_t source = {&fake_ops, &fake};
    mysql_column_definition_t column = one_column();
    mysql_cursor_config_t config = default_config();
    orm_row_cursor cursor = {0};
    orm_error_t error;
    cserde_reader reader = {0};
    orm_row_cursor_step step;

    memset(&error, 0, sizeof(error));
    error.struct_size = (uint32_t)sizeof(error);
    check_equal(mysql_cursor_start(
                    &cursor, &source, &column, 1u, &config, &error),
                ORM_STATUS_OK);

    step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_ERROR);
    check_equal(step.status, ORM_STATUS_CONNECTION_ERROR);
    check_equal(strcmp(step.message, "connection lost"), 0);

    step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_DONE);

    cursor.ops->destroy(cursor.context);
    check_equal(fake.destroy_count, 1u);
  }

  it("enforces aggregate row-count and byte budgets") {
    static const uint8_t row1[] = {0x00,0x00,0x01};
    static const uint8_t row2[] = {0x00,0x00,0x02};
    const mysql_cursor_source_step_t steps[] = {
      {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, row1, sizeof(row1)},
      {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, row2, sizeof(row2)}
    };
    fake_source_t fake = {steps, 2u, 0u, 0u, 0u};
    mysql_cursor_source_t source = {&fake_ops, &fake};
    mysql_column_definition_t column = one_column();
    mysql_cursor_config_t config =
        MYSQL_CURSOR_CONFIG_INIT(1u, 64u, 1u, 8u, 8u);
    orm_row_cursor cursor = {0};
    orm_error_t error;
    cserde_reader reader = {0};
    orm_row_cursor_step step;

    memset(&error, 0, sizeof(error));
    error.struct_size = (uint32_t)sizeof(error);
    check_equal(mysql_cursor_start(
                    &cursor, &source, &column, 1u, &config, &error),
                ORM_STATUS_OK);

    step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_ROW);

    step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_ERROR);
    check_equal(step.status, ORM_STATUS_LIMIT_EXCEEDED);

    cursor.ops->destroy(cursor.context);
  }

  it("enforces per-row storage bounds before exposing a reader") {
    static const uint8_t row[] = {0x00,0x00,0x01};
    const mysql_cursor_source_step_t steps[] = {
      {MYSQL_CURSOR_SOURCE_ROW, MYSQL_SESSION_OK, NULL, row, sizeof(row)}
    };
    fake_source_t fake = {steps, 1u, 0u, 0u, 0u};
    mysql_cursor_source_t source = {&fake_ops, &fake};
    mysql_column_definition_t column = one_column();
    mysql_cursor_config_t config =
        MYSQL_CURSOR_CONFIG_INIT(1u, 64u, 1u, 8u, 2u);
    orm_row_cursor cursor = {0};
    orm_error_t error;
    cserde_reader reader = {0};
    orm_row_cursor_step step;

    memset(&error, 0, sizeof(error));
    error.struct_size = (uint32_t)sizeof(error);
    check_equal(mysql_cursor_start(
                    &cursor, &source, &column, 1u, &config, &error),
                ORM_STATUS_OK);

    step = cursor.ops->next(cursor.context, &reader);
    check_equal(step.kind, ORM_ROW_CURSOR_ERROR);
    check_equal(step.status, ORM_STATUS_LIMIT_EXCEEDED);

    cursor.ops->destroy(cursor.context);
  }

  it("rejects invalid source/configuration without moving ownership") {
    const mysql_cursor_source_step_t steps[] = {
      MYSQL_CURSOR_SOURCE_STEP_INIT
    };
    fake_source_t fake = {steps, 1u, 0u, 0u, 0u};
    mysql_cursor_source_t source = {&fake_ops, &fake};
    mysql_column_definition_t column = one_column();
    mysql_cursor_config_t config = default_config();
    orm_row_cursor cursor = {0};
    orm_error_t error;

    memset(&error, 0, sizeof(error));
    error.struct_size = (uint32_t)sizeof(error);
    config.max_result_rows = 0u;
    check_equal(mysql_cursor_start(
                    &cursor, &source, &column, 1u, &config, &error),
                ORM_STATUS_INVALID_ARGUMENT);
    check_true(source.ops == &fake_ops);
    check_true(source.context == &fake);
    check_null(cursor.ops);
    check_null(cursor.context);
    check_equal(fake.destroy_count, 0u);
  }
  it("preserves ORM error semantics when a native source fails") {
    const struct {
      mysql_session_status_t native_status;
      orm_status_t expected_status;
    } cases[] = {
      {MYSQL_SESSION_INVALID, ORM_STATUS_INVALID_ARGUMENT},
      {MYSQL_SESSION_INVALID_STATE, ORM_STATUS_INVALID_STATE},
      {MYSQL_SESSION_IO, ORM_STATUS_CONNECTION_ERROR},
      {MYSQL_SESSION_AUTH, ORM_STATUS_CONNECTION_ERROR},
      {MYSQL_SESSION_TIMEOUT, ORM_STATUS_CONNECTION_ERROR},
      {MYSQL_SESSION_PROTOCOL, ORM_STATUS_DATASTORE_ERROR},
      {MYSQL_SESSION_COMMIT_UNKNOWN, ORM_STATUS_COMMIT_UNKNOWN}
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      const mysql_cursor_source_step_t steps[] = {
        {MYSQL_CURSOR_SOURCE_ERROR, cases[i].native_status,
         "native failure", NULL, 0u}
      };
      fake_source_t fake = {steps, 1u, 0u, 0u, 0u};
      mysql_cursor_source_t source = {&fake_ops, &fake};
      mysql_column_definition_t column = one_column();
      mysql_cursor_config_t config = default_config();
      orm_row_cursor cursor = {0};
      orm_error_t error = {0};
      cserde_reader reader = {0};
      orm_status_t status;
      error.struct_size = (uint32_t)sizeof(error);
      status = mysql_cursor_start(&cursor, &source, &column, 1u, &config, &error);
      check_equal(status, ORM_STATUS_OK);
      if (status == ORM_STATUS_OK) {
        const orm_row_cursor_step step = cursor.ops->next(cursor.context, &reader);
        check_equal(step.kind, ORM_ROW_CURSOR_ERROR);
        check_equal(step.status, cases[i].expected_status);
        check_equal(cursor.ops->next(cursor.context, &reader).kind,
                    ORM_ROW_CURSOR_DONE);
        cursor.ops->destroy(cursor.context);
        check_equal(fake.destroy_count, 1u);
      }
    }
  }

}
