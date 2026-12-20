#include "orm.h"
#include <orm_runtime.h>
#include "../../support/async_query.h"
#include "../../support/guarded_update.h"

#include <cmeta/struct.h>
#include <core/clock.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MYSQL_DRIVER_LIVE_DATA_PREFIX_SIZE                                  \
  (offsetof(cmeta_data_desc, shape) +                                      \
   sizeof(((cmeta_data_desc *)0)->shape))

Struct(mysql_driver_live_row, (long, s));

static const cmeta_type_identity mysql_driver_live_row_identity =
    CMETA_TYPE_ID_ATOM_INIT("orm.test.MySQLDriverLiveRow");
static const cmeta_type_traits mysql_driver_live_row_traits = {
    .flags = CMETA_TRAIT_TRIVIAL_COPY | CMETA_TRAIT_TRIVIAL_DESTROY};
static const cmeta_type_desc mysql_driver_live_row_type = {
    .name = "mysql_driver_live_row",
    .size = sizeof(mysql_driver_live_row),
    .align = _Alignof(mysql_driver_live_row),
    .kind = CMETA_T_OBJECT,
    .traits = &mysql_driver_live_row_traits,
    .identity = &mysql_driver_live_row_identity};
static const cmeta_data_field_desc mysql_driver_live_row_fields[] = {
    {"orm.test.MySQLDriverLiveRow.s", "s",
     offsetof(mysql_driver_live_row, s), &cmeta_data_long}};
static const cmeta_data_struct_shape mysql_driver_live_row_shape = {
    .layout = StructMeta(mysql_driver_live_row),
    .fields = mysql_driver_live_row_fields,
    .field_count = 1u};
static const cmeta_data_desc mysql_driver_live_row_data = {
    .struct_size = MYSQL_DRIVER_LIVE_DATA_PREFIX_SIZE,
    .abi_version = CMETA_DATA_DESC_ABI_VERSION,
    .stable_id = "orm.test.MySQLDriverLiveRow.data",
    .display_name = "MySQLDriverLiveRow",
    .kind = CMETA_DATA_STRUCT,
    .storage_type = &mysql_driver_live_row_type,
    .shape = &mysql_driver_live_row_shape};

static int fail_status(
    const char *operation, orm_status_t got,
    orm_status_t expected, const orm_error_t *error) {
  if (got == expected)
    return 0;
  fprintf(stderr, "%s: expected=%d got=%d message=%s\n",
          operation, (int)expected, (int)got,
          error != NULL ? error->message : "");
  return 1;
}

static int run_command(
    orm_query_t *query, orm_error_t *error,
    uint64_t *affected) {
  cflow_publisher publisher = {0};
  orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
  cflow_step step;
  orm_status_t status =
      orm_query_open_command_flow(query, &publisher, error);
  if (status != ORM_STATUS_OK)
    return fail_status(
        "open MySQL command Publisher",
        status, ORM_STATUS_OK, error);

  step = cflow_publisher_resume(&publisher, NULL, &result);
  cflow_publisher_destroy(&publisher);
  if (step.kind != CFLOW_STEP_VALUE_AND_DONE) {
    fprintf(stderr, "MySQL command Publisher step=%d message=%s\n",
            (int)step.kind,
            step.error != NULL ? step.error : "");
    return 1;
  }
  if (affected != NULL)
    *affected = result.affected_rows;
  return 0;
}

static int run_command_in_transaction(
    orm_query_t *query, orm_transaction_t *transaction,
    orm_error_t *error, uint64_t *affected) {
  orm_result_t *result = NULL;
  uint64_t count = 0u;
  orm_status_t status;

  if (affected != NULL)
    *affected = 0u;
  status = orm_query_execute_in_transaction(
      query, transaction, &result, error);
  if (status != ORM_STATUS_OK) {
    orm_result_destroy(result);
    return fail_status(
        "execute MySQL transaction command",
        status, ORM_STATUS_OK, error);
  }
  status = orm_result_affected_rows(
      result, &count, error);
  orm_result_destroy(result);
  if (status != ORM_STATUS_OK)
    return fail_status(
        "read MySQL transaction affected_rows",
        status, ORM_STATUS_OK, error);
  if (affected != NULL)
    *affected = count;
  return 0;
}

static int read_probe(
    orm_connection_t *connection, orm_error_t *error) {
  orm_query_t *query = NULL;
  orm_flow_config_t flow;
  cflow_publisher publisher = {0};
  mysql_driver_live_row row = {0};
  cflow_step step;
  int failed = 0;

  if (fail_status(
          "create MySQL RAW SELECT",
          orm_raw(
              connection,
              orm_view("SELECT s FROM m3_probe WHERE s=?1"),
              &query, error),
          ORM_STATUS_OK, error))
    return 1;
  if (fail_status(
          "bind MySQL RAW SELECT parameter",
          orm_query_bind(query, orm_i64(-42), error),
          ORM_STATUS_OK, error)) {
    orm_query_destroy(query);
    return 1;
  }

  orm_flow_config(&flow, &mysql_driver_live_row_data);
  if (fail_status(
          "open MySQL RAW row Publisher",
          orm_query_open_flow(query, &flow, &publisher, error),
          ORM_STATUS_OK, error)) {
    orm_query_destroy(query);
    return 1;
  }

  step = cflow_publisher_resume(&publisher, NULL, &row);
  if (step.kind != CFLOW_STEP_VALUE || row.s != -42L) {
    fprintf(stderr, "MySQL RAW SELECT mismatch step=%d s=%ld\n",
            (int)step.kind, row.s);
    failed = 1;
  }
  if (!failed) {
    step = cflow_publisher_resume(&publisher, NULL, &row);
    if (step.kind != CFLOW_STEP_DONE) {
      fprintf(stderr,
              "MySQL RAW SELECT expected DONE got=%d\n",
              (int)step.kind);
      failed = 1;
    }
  }

  cflow_publisher_destroy(&publisher);
  orm_query_destroy(query);
  return failed;
}


static orm_connection_t *connect_database(
    orm_runtime_t *runtime,
    const char *host, const char *port,
    const char *user, const char *password,
    const char *database, const char *ca_file,
    const char *server_name, orm_error_t *error) {
  orm_config_t config;
  orm_option_t options[8];
  orm_connection_t *connection = NULL;

  orm_config(&config);
  options[0] = (orm_option_t){orm_view("host"), orm_view(host)};
  options[1] = (orm_option_t){orm_view("port"), orm_view(port)};
  options[2] = (orm_option_t){orm_view("username"), orm_view(user)};
  options[3] = (orm_option_t){orm_view("password"), orm_view(password)};
  options[4] = (orm_option_t){orm_view("database"), orm_view(database)};
  options[5] = (orm_option_t){orm_view("ca_file"), orm_view(ca_file)};
  options[6] = (orm_option_t){orm_view("server_name"), orm_view(server_name)};
  /* The transport read timeout must outlive the delayed statement. Only
   * the ORM deadline or explicit cancellation should stop the async job. */
  options[7] = (orm_option_t){orm_view("timeout_ms"), orm_view("15000")};
  config.driver = orm_view("drivers/mysql");
  config.options = options;
  config.option_count = 8u;

  if (orm_runtime_connect(runtime, &config, &connection, error) !=
      ORM_STATUS_OK)
    return NULL;
  return connection;
}

static int update_driver_value(
    orm_connection_t *connection, int64_t delta,
    orm_error_t *error) {
  orm_query_t *query = NULL;
  uint64_t affected = 0u;
  int failed = 0;

  if (orm_raw(
          connection,
          orm_view("UPDATE m4_driver SET n=n+?1 WHERE s=?2"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_bind(query, orm_i64(delta), error) != ORM_STATUS_OK ||
      orm_query_bind(query, orm_i64(-13), error) != ORM_STATUS_OK ||
      run_command(query, error, &affected) != 0 ||
      affected != UINT64_C(1)) {
    fprintf(stderr,
            "MySQL datasource UPDATE failed affected=%llu message=%s\n",
            (unsigned long long)affected,
            error != NULL ? error->message : "");
    failed = 1;
  }
  orm_query_destroy(query);
  return failed;
}

static int read_driver_value(
    orm_connection_t *connection, long expected,
    orm_error_t *error) {
  orm_query_t *query = NULL;
  orm_flow_config_t flow;
  cflow_publisher publisher = {0};
  mysql_driver_live_row row = {0};
  cflow_step step;
  int failed = 0;

  if (orm_raw(
          connection,
          orm_view("SELECT n AS s FROM m4_driver WHERE s=?1"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_bind(query, orm_i64(-13), error) != ORM_STATUS_OK) {
    orm_query_destroy(query);
    return 1;
  }

  orm_flow_config(&flow, &mysql_driver_live_row_data);
  if (orm_query_open_flow(query, &flow, &publisher, error) !=
      ORM_STATUS_OK) {
    orm_query_destroy(query);
    return 1;
  }

  step = cflow_publisher_resume(&publisher, NULL, &row);
  if (step.kind != CFLOW_STEP_VALUE || row.s != expected) {
    fprintf(stderr,
            "MySQL datasource SELECT mismatch step=%d got=%ld expected=%ld\n",
            (int)step.kind, row.s, expected);
    failed = 1;
  }
  if (!failed) {
    step = cflow_publisher_resume(&publisher, NULL, &row);
    if (step.kind != CFLOW_STEP_DONE) {
      fprintf(stderr,
              "MySQL datasource SELECT expected DONE got=%d\n",
              (int)step.kind);
      failed = 1;
    }
  }

  cflow_publisher_destroy(&publisher);
  orm_query_destroy(query);
  return failed;
}


static int structured_insert(
    orm_connection_t *connection, int64_t id, int64_t value,
    orm_error_t *error) {
  orm_query_t *query = NULL;
  uint64_t affected = 0u;
  int failed = 0;

  if (orm_insert(
          connection, orm_view("structured_items"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_set(
          query, orm_view("id"), orm_i64(id), error) !=
          ORM_STATUS_OK ||
      orm_query_set(
          query, orm_view("s"), orm_i64(value), error) !=
          ORM_STATUS_OK ||
      orm_query_set(
          query, orm_view("note"), orm_null(), error) !=
          ORM_STATUS_OK ||
      run_command(query, error, &affected) != 0 ||
      affected != UINT64_C(1)) {
    fprintf(stderr,
            "MySQL structured INSERT failed affected=%llu message=%s\n",
            (unsigned long long)affected,
            error != NULL ? error->message : "");
    failed = 1;
  }
  orm_query_destroy(query);
  return failed;
}

static int structured_update(
    orm_connection_t *connection, int64_t id, int64_t value,
    orm_error_t *error) {
  orm_query_t *query = NULL;
  uint64_t affected = 0u;
  int failed = 0;

  if (orm_update(
          connection, orm_view("structured_items"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_set(
          query, orm_view("s"), orm_i64(value), error) !=
          ORM_STATUS_OK ||
      orm_query_where(
          query, orm_view("id"), ORM_COMPARE_EQUAL,
          orm_i64(id), error) != ORM_STATUS_OK ||
      run_command(query, error, &affected) != 0 ||
      affected != UINT64_C(1)) {
    fprintf(stderr,
            "MySQL structured UPDATE failed affected=%llu message=%s\n",
            (unsigned long long)affected,
            error != NULL ? error->message : "");
    failed = 1;
  }
  orm_query_destroy(query);
  return failed;
}

static int structured_delete(
    orm_connection_t *connection, int64_t id,
    orm_error_t *error) {
  orm_query_t *query = NULL;
  uint64_t affected = 0u;
  int failed = 0;

  if (orm_delete(
          connection, orm_view("structured_items"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_where(
          query, orm_view("id"), ORM_COMPARE_EQUAL,
          orm_i64(id), error) != ORM_STATUS_OK ||
      run_command(query, error, &affected) != 0 ||
      affected != UINT64_C(1)) {
    fprintf(stderr,
            "MySQL structured DELETE failed affected=%llu message=%s\n",
            (unsigned long long)affected,
            error != NULL ? error->message : "");
    failed = 1;
  }
  orm_query_destroy(query);
  return failed;
}

static int structured_read(
    orm_connection_t *connection, int64_t id,
    long expected, int expect_present,
    orm_error_t *error) {
  orm_query_t *query = NULL;
  orm_flow_config_t flow;
  cflow_publisher publisher = {0};
  mysql_driver_live_row row = {0};
  cflow_step step;
  int failed = 0;

  if (orm_query_create(
          connection, orm_view("structured_items"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_add_column(
          query, orm_view("s"), error) != ORM_STATUS_OK ||
      orm_query_where(
          query, orm_view("id"), ORM_COMPARE_EQUAL,
          orm_i64(id), error) != ORM_STATUS_OK) {
    orm_query_destroy(query);
    return 1;
  }

  orm_flow_config(&flow, &mysql_driver_live_row_data);
  if (orm_query_open_flow(
          query, &flow, &publisher, error) != ORM_STATUS_OK) {
    orm_query_destroy(query);
    return 1;
  }

  step = cflow_publisher_resume(&publisher, NULL, &row);
  if (expect_present) {
    if ((step.kind != CFLOW_STEP_VALUE &&
         step.kind != CFLOW_STEP_VALUE_AND_DONE) ||
        row.s != expected) {
      fprintf(stderr,
              "MySQL structured SELECT mismatch step=%d got=%ld expected=%ld\n",
              (int)step.kind, row.s, expected);
      failed = 1;
    } else if (step.kind == CFLOW_STEP_VALUE) {
      step = cflow_publisher_resume(&publisher, NULL, &row);
      if (step.kind != CFLOW_STEP_DONE) {
        fprintf(stderr,
                "MySQL structured SELECT expected DONE got=%d\n",
                (int)step.kind);
        failed = 1;
      }
    }
  } else if (step.kind != CFLOW_STEP_DONE) {
    fprintf(stderr,
            "MySQL structured SELECT expected empty result got=%d\n",
            (int)step.kind);
    failed = 1;
  }

  cflow_publisher_destroy(&publisher);
  orm_query_destroy(query);
  return failed;
}


static int view_equals(
    orm_string_view_t value, const char *expected) {
  const size_t size = strlen(expected);
  return value.len == size &&
         (size == 0u || memcmp(value.data, expected, size) == 0);
}

static int qualify_live_values(
    orm_connection_t *connection, orm_error_t *error) {
  static const unsigned char expected_blob[] = {
      0x00u, 0x7fu, 0xffu};
  orm_query_t *query = NULL;
  orm_result_t *result = NULL;
  orm_string_view_t text = {0};
  orm_blob_t blob = {0};
  uint64_t u = 0u;
  uint64_t rows = 0u;
  uint64_t columns = 0u;
  uint8_t is_null = 0u;
  int failed = 0;

  if (orm_raw(
          connection,
          orm_view(
              "SELECT n_null,u,b,decv,d,t,dt "
              "FROM m5_values WHERE id=?1"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_bind(
          query, orm_i64(1), error) != ORM_STATUS_OK ||
      orm_query_execute(
          query, &result, error) != ORM_STATUS_OK) {
    fprintf(stderr,
            "MySQL live value SELECT failed: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  if (orm_result_row_count(
          result, &rows, error) != ORM_STATUS_OK ||
      orm_result_column_count(
          result, &columns, error) != ORM_STATUS_OK ||
      rows != UINT64_C(1) || columns != UINT64_C(7)) {
    fprintf(stderr,
            "MySQL live value shape mismatch rows=%llu columns=%llu message=%s\n",
            (unsigned long long)rows,
            (unsigned long long)columns,
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  if (orm_result_is_null(
          result, 0u, 0u, &is_null, error) != ORM_STATUS_OK ||
      is_null != 1u) {
    fprintf(stderr, "MySQL live NULL mapping failed: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
  }

  if (!failed &&
      (orm_result_get_uint64(
           result, 0u, 1u, &u, error) != ORM_STATUS_OK ||
       u != UINT64_MAX)) {
    fprintf(stderr,
            "MySQL live uint64 mapping failed got=%llu message=%s\n",
            (unsigned long long)u,
            error != NULL ? error->message : "");
    failed = 1;
  }

  if (!failed &&
      (orm_result_get_blob(
           result, 0u, 2u, &blob, error) != ORM_STATUS_OK ||
       blob.size != sizeof(expected_blob) ||
       memcmp(blob.data, expected_blob, sizeof(expected_blob)) != 0)) {
    fprintf(stderr,
            "MySQL live BLOB mapping failed size=%zu message=%s\n",
            blob.size, error != NULL ? error->message : "");
    failed = 1;
  }

  if (!failed &&
      (orm_result_get_text(
           result, 0u, 3u, &text, error) != ORM_STATUS_OK ||
       !view_equals(text, "1234567890123.456789"))) {
    fprintf(stderr,
            "MySQL live DECIMAL mapping failed value=%.*s message=%s\n",
            (int)text.len, text.data != NULL ? text.data : "",
            error != NULL ? error->message : "");
    failed = 1;
  }

  if (!failed &&
      (orm_result_get_text(
           result, 0u, 4u, &text, error) != ORM_STATUS_OK ||
       !view_equals(text, "2026-09-28"))) {
    fprintf(stderr,
            "MySQL live DATE mapping failed value=%.*s message=%s\n",
            (int)text.len, text.data != NULL ? text.data : "",
            error != NULL ? error->message : "");
    failed = 1;
  }

  if (!failed &&
      (orm_result_get_text(
           result, 0u, 5u, &text, error) != ORM_STATUS_OK ||
       !view_equals(text, "12:34:56.123456"))) {
    fprintf(stderr,
            "MySQL live TIME mapping failed value=%.*s message=%s\n",
            (int)text.len, text.data != NULL ? text.data : "",
            error != NULL ? error->message : "");
    failed = 1;
  }

  if (!failed &&
      (orm_result_get_text(
           result, 0u, 6u, &text, error) != ORM_STATUS_OK ||
       !view_equals(text, "2026-09-28 12:34:56.654321"))) {
    fprintf(stderr,
            "MySQL live DATETIME mapping failed value=%.*s message=%s\n",
            (int)text.len, text.data != NULL ? text.data : "",
            error != NULL ? error->message : "");
    failed = 1;
  }

cleanup:
  orm_result_destroy(result);
  orm_query_destroy(query);
  return failed;
}

static int qualify_constraint(
    orm_connection_t *connection, orm_error_t *error) {
  orm_query_t *query = NULL;
  orm_result_t *result = NULL;
  orm_status_t status;
  int failed = 0;

  if (orm_insert(
          connection, orm_view("m5_constraint"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_set(
          query, orm_view("id"), orm_i64(1), error) !=
          ORM_STATUS_OK ||
      orm_query_set(
          query, orm_view("note"), orm_text("duplicate"), error) !=
          ORM_STATUS_OK) {
    fprintf(stderr,
            "prepare MySQL duplicate constraint query failed: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  status = orm_query_execute(query, &result, error);
  if (status != ORM_STATUS_CONSTRAINT || result != NULL) {
    fprintf(stderr,
            "MySQL duplicate constraint expected=%d got=%d result=%p message=%s\n",
            (int)ORM_STATUS_CONSTRAINT, (int)status,
            (void *)result,
            error != NULL ? error->message : "");
    failed = 1;
  }

cleanup:
  orm_result_destroy(result);
  orm_query_destroy(query);
  return failed;
}

static int qualify_row_limit(
    orm_runtime_t *runtime,
    const char *host, const char *port,
    const char *user, const char *password,
    const char *database, const char *ca_file,
    const char *server_name, orm_error_t *error) {
  orm_config_t config;
  orm_option_t options[8];
  orm_connection_t *connection = NULL;
  orm_query_t *query = NULL;
  orm_result_t *result = NULL;
  orm_status_t status;
  int failed = 0;

  orm_config(&config);
  options[0] = (orm_option_t){orm_view("host"), orm_view(host)};
  options[1] = (orm_option_t){orm_view("port"), orm_view(port)};
  options[2] = (orm_option_t){orm_view("username"), orm_view(user)};
  options[3] = (orm_option_t){orm_view("password"), orm_view(password)};
  options[4] = (orm_option_t){orm_view("database"), orm_view(database)};
  options[5] = (orm_option_t){orm_view("ca_file"), orm_view(ca_file)};
  options[6] = (orm_option_t){orm_view("server_name"), orm_view(server_name)};
  options[7] = (orm_option_t){orm_view("timeout_ms"), orm_view("5000")};
  config.driver = orm_view("drivers/mysql");
  config.options = options;
  config.option_count = 8u;
  config.max_result_rows = 1u;

  if (orm_runtime_connect(
          runtime, &config, &connection, error) != ORM_STATUS_OK) {
    fprintf(stderr,
            "connect bounded MySQL datasource failed: %s\n",
            error != NULL ? error->message : "");
    return 1;
  }

  if (orm_raw(
          connection,
          orm_view("SELECT 1 AS s UNION ALL SELECT 2 AS s"),
          &query, error) != ORM_STATUS_OK) {
    failed = 1;
    goto cleanup;
  }

  status = orm_query_execute(query, &result, error);
  if (status != ORM_STATUS_LIMIT_EXCEEDED || result != NULL) {
    fprintf(stderr,
            "MySQL row limit expected=%d got=%d result=%p message=%s\n",
            (int)ORM_STATUS_LIMIT_EXCEEDED, (int)status,
            (void *)result,
            error != NULL ? error->message : "");
    failed = 1;
  }

cleanup:
  orm_result_destroy(result);
  orm_query_destroy(query);
  orm_disconnect(connection);
  return failed;
}


static int qualify_cancel_lease(
    orm_runtime_t *runtime,
    const char *host, const char *port,
    const char *user, const char *password,
    const char *database, const char *ca_file,
    const char *server_name, orm_error_t *error) {
  orm_connection_t *connection = NULL;
  orm_query_t *query = NULL;
  orm_query_t *probe = NULL;
  orm_result_t *probe_result = NULL;
  orm_flow_config_t flow;
  cflow_publisher publisher = {0};
  mysql_driver_live_row row = {0};
  cflow_step step;
  int64_t value = 0;
  int failed = 0;

  connection = connect_database(
      runtime, host, port, user, password,
      database, ca_file, server_name, error);
  if (connection == NULL) {
    fprintf(stderr,
            "connect MySQL cancel datasource failed: %s\n",
            error != NULL ? error->message : "");
    return 1;
  }

  if (orm_raw(
          connection,
          orm_view(
              "WITH RECURSIVE seq(n) AS ("
              "SELECT 1 UNION ALL SELECT n+1 FROM seq WHERE n<32"
              ") SELECT n AS s FROM seq"),
          &query, error) != ORM_STATUS_OK) {
    failed = 1;
    goto cleanup;
  }

  orm_flow_config(&flow, &mysql_driver_live_row_data);
  if (orm_query_open_flow(
          query, &flow, &publisher, error) != ORM_STATUS_OK) {
    failed = 1;
    goto cleanup;
  }

  step = cflow_publisher_resume(&publisher, NULL, &row);
  if (step.kind != CFLOW_STEP_VALUE || row.s != 1L) {
    fprintf(stderr,
            "MySQL cancel publisher first row mismatch step=%d value=%ld\n",
            (int)step.kind, row.s);
    failed = 1;
    goto cleanup;
  }

  if (orm_query_close(query, error) != ORM_STATUS_BUSY ||
      orm_connection_close(connection, error) != ORM_STATUS_BUSY) {
    fprintf(stderr,
            "MySQL live Publisher did not retain query/connection lease: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  cflow_publisher_cancel(&publisher);

  if (orm_query_close(query, error) != ORM_STATUS_BUSY ||
      orm_connection_close(connection, error) != ORM_STATUS_BUSY) {
    fprintf(stderr,
            "MySQL cancel released ownership before Publisher terminal: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  cflow_publisher_destroy(&publisher);
  memset(&publisher, 0, sizeof(publisher));

  if (orm_query_close(query, error) != ORM_STATUS_OK) {
    fprintf(stderr,
            "MySQL query stayed BUSY after Publisher destroy: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }
  orm_query_release(query);
  query = NULL;

  /*
   * Early cancellation closes only the in-flight physical CNet session.
   * The logical datasource remains healthy and can create a fresh session.
   */
  if (orm_raw(
          connection, orm_view("SELECT 42"),
          &probe, error) != ORM_STATUS_OK ||
      orm_query_execute(
          probe, &probe_result, error) != ORM_STATUS_OK ||
      orm_result_get_int64(
          probe_result, 0u, 0u, &value, error) != ORM_STATUS_OK ||
      value != INT64_C(42)) {
    fprintf(stderr,
            "MySQL datasource unusable after early cancel value=%lld message=%s\n",
            (long long)value,
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  orm_result_destroy(probe_result);
  probe_result = NULL;
  orm_query_destroy(probe);
  probe = NULL;

  if (orm_connection_close(connection, error) != ORM_STATUS_OK) {
    fprintf(stderr,
            "MySQL connection stayed BUSY after cancel terminal: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }
  orm_connection_release(connection);
  connection = NULL;

cleanup:
  if (cflow_publisher_valid(&publisher))
    cflow_publisher_destroy(&publisher);
  orm_result_destroy(probe_result);
  orm_query_destroy(probe);
  if (query != NULL) {
    (void)orm_query_close(query, error);
    orm_query_release(query);
  }
  if (connection != NULL) {
    (void)orm_connection_close(connection, error);
    orm_connection_release(connection);
  }
  return failed;
}


static int qualify_transaction_rows(
    orm_connection_t *connection, orm_error_t *error) {
  orm_transaction_t *transaction = NULL;
  orm_query_t *query = NULL;
  orm_result_t *command_result = NULL;
  orm_flow_config_t flow;
  cflow_publisher publisher = {0};
  mysql_driver_live_row row = {0};
  cflow_step step;
  uint64_t affected = 0u;
  int failed = 0;

  if (orm_transaction_begin(
          connection, ORM_ISOLATION_READ_COMMITTED,
          &transaction, error) != ORM_STATUS_OK) {
    fprintf(stderr,
            "begin MySQL transaction-row qualification failed: %s\n",
            error != NULL ? error->message : "");
    return 1;
  }

  if (orm_update(
          connection, orm_view("structured_items"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_set(
          query, orm_view("s"), orm_i64(99), error) !=
          ORM_STATUS_OK ||
      orm_query_where(
          query, orm_view("id"), ORM_COMPARE_EQUAL,
          orm_i64(1), error) != ORM_STATUS_OK ||
      orm_query_execute_in_transaction(
          query, transaction, &command_result, error) !=
          ORM_STATUS_OK ||
      orm_result_affected_rows(
          command_result, &affected, error) != ORM_STATUS_OK ||
      affected != UINT64_C(1)) {
    fprintf(stderr,
            "prepare MySQL transaction-row fixture failed affected=%llu message=%s\n",
            (unsigned long long)affected,
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }
  orm_result_destroy(command_result);
  command_result = NULL;
  orm_query_destroy(query);
  query = NULL;

  if (orm_query_create(
          connection, orm_view("structured_items"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_add_column(
          query, orm_view("s"), error) != ORM_STATUS_OK ||
      orm_query_where(
          query, orm_view("id"), ORM_COMPARE_EQUAL,
          orm_i64(1), error) != ORM_STATUS_OK) {
    failed = 1;
    goto cleanup;
  }

  orm_flow_config(&flow, &mysql_driver_live_row_data);
  if (orm_query_open_flow_in_transaction(
          query, transaction, &flow, &publisher, error) !=
      ORM_STATUS_OK) {
    fprintf(stderr,
            "open MySQL transaction row Publisher failed: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  step = cflow_publisher_resume(&publisher, NULL, &row);
  if (step.kind != CFLOW_STEP_VALUE || row.s != 99L) {
    fprintf(stderr,
            "MySQL transaction row mismatch step=%d s=%ld\n",
            (int)step.kind, row.s);
    failed = 1;
    goto cleanup;
  }

  if (orm_transaction_rollback(transaction, error) !=
      ORM_STATUS_BUSY) {
    fprintf(stderr,
            "transaction row Publisher did not retain transaction lease: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  step = cflow_publisher_resume(&publisher, NULL, &row);
  if (step.kind != CFLOW_STEP_DONE) {
    fprintf(stderr,
            "MySQL transaction row expected DONE got=%d\n",
            (int)step.kind);
    failed = 1;
    goto cleanup;
  }

  cflow_publisher_destroy(&publisher);
  memset(&publisher, 0, sizeof(publisher));
  orm_query_destroy(query);
  query = NULL;

  /*
   * Early cancel inside a transaction drains only inside the configured result
   * budget, preserves the same physical transaction session, and still keeps
   * the public transaction owner BUSY until Publisher destroy.
   */
  if (orm_raw(
          connection,
          orm_view(
              "SELECT 1 AS s UNION ALL SELECT 2 AS s "
              "UNION ALL SELECT 3 AS s"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_open_flow_in_transaction(
          query, transaction, &flow, &publisher, error) !=
          ORM_STATUS_OK) {
    fprintf(stderr,
            "open cancellable MySQL transaction Publisher failed: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  step = cflow_publisher_resume(&publisher, NULL, &row);
  if (step.kind != CFLOW_STEP_VALUE || row.s != 1L) {
    fprintf(stderr,
            "cancellable MySQL transaction row mismatch step=%d s=%ld\n",
            (int)step.kind, row.s);
    failed = 1;
    goto cleanup;
  }

  cflow_publisher_cancel(&publisher);
  if (orm_transaction_rollback(transaction, error) !=
      ORM_STATUS_BUSY) {
    fprintf(stderr,
            "transaction cancel released owner before Publisher destroy: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  cflow_publisher_destroy(&publisher);
  memset(&publisher, 0, sizeof(publisher));
  orm_query_destroy(query);
  query = NULL;

  /* Same persistent session remains usable after bounded cancel-drain. */
  if (orm_update(
          connection, orm_view("structured_items"),
          &query, error) != ORM_STATUS_OK ||
      orm_query_set(
          query, orm_view("s"), orm_i64(98), error) !=
          ORM_STATUS_OK ||
      orm_query_where(
          query, orm_view("id"), ORM_COMPARE_EQUAL,
          orm_i64(1), error) != ORM_STATUS_OK ||
      orm_query_execute_in_transaction(
          query, transaction, &command_result, error) !=
          ORM_STATUS_OK ||
      orm_result_affected_rows(
          command_result, &affected, error) != ORM_STATUS_OK ||
      affected != UINT64_C(1)) {
    fprintf(stderr,
            "MySQL transaction session was not reusable after row cancel: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  orm_result_destroy(command_result);
  command_result = NULL;
  orm_query_destroy(query);
  query = NULL;

  if (orm_transaction_rollback(transaction, error) != ORM_STATUS_OK) {
    fprintf(stderr,
            "rollback MySQL transaction-row qualification failed: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }
  orm_transaction_destroy(transaction);
  transaction = NULL;

  if (structured_read(
          connection, INT64_C(1), 41L, 1, error) != 0)
    failed = 1;

cleanup:
  if (cflow_publisher_valid(&publisher))
    cflow_publisher_destroy(&publisher);
  orm_result_destroy(command_result);
  orm_query_destroy(query);
  if (transaction != NULL) {
    (void)orm_transaction_rollback(transaction, error);
    orm_transaction_destroy(transaction);
  }
  return failed;
}


static int qualify_implicit_commit_guard(
    orm_connection_t *connection, orm_error_t *error) {
  orm_transaction_t *transaction = NULL;
  orm_query_t *query = NULL;
  orm_result_t *result = NULL;
  orm_flow_config_t flow;
  cflow_publisher publisher = {0};
  mysql_driver_live_row row = {0};
  cflow_step step;
  orm_status_t status;
  int failed = 0;

  if (orm_transaction_begin(
          connection, ORM_ISOLATION_READ_COMMITTED,
          &transaction, error) != ORM_STATUS_OK) {
    fprintf(stderr,
            "begin MySQL implicit-commit guard transaction failed: %s\n",
            error != NULL ? error->message : "");
    return 1;
  }

  if (orm_raw(
          connection,
          orm_view("CREATE TABLE m5_ddl_guard(id INT PRIMARY KEY)"),
          &query, error) != ORM_STATUS_OK) {
    failed = 1;
    goto cleanup;
  }

  status = orm_query_execute_in_transaction(
      query, transaction, &result, error);
  if (status != ORM_STATUS_UNSUPPORTED || result != NULL) {
    fprintf(stderr,
            "MySQL managed DDL guard expected=%d got=%d result=%p message=%s\n",
            (int)ORM_STATUS_UNSUPPORTED, (int)status,
            (void *)result,
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }

  orm_query_destroy(query);
  query = NULL;

  if (orm_transaction_rollback(transaction, error) != ORM_STATUS_OK) {
    fprintf(stderr,
            "rollback after rejected MySQL DDL failed: %s\n",
            error != NULL ? error->message : "");
    failed = 1;
    goto cleanup;
  }
  orm_transaction_destroy(transaction);
  transaction = NULL;

  if (orm_raw(
          connection,
          orm_view(
              "SELECT IF(EXISTS("
              "SELECT 1 FROM information_schema.tables "
              "WHERE table_schema=DATABASE() "
              "AND table_name='m5_ddl_guard'"
              "),1,0) AS s"),
          &query, error) != ORM_STATUS_OK) {
    failed = 1;
    goto cleanup;
  }

  orm_flow_config(&flow, &mysql_driver_live_row_data);
  if (orm_query_open_flow(
          query, &flow, &publisher, error) != ORM_STATUS_OK) {
    failed = 1;
    goto cleanup;
  }

  step = cflow_publisher_resume(&publisher, NULL, &row);
  if ((step.kind != CFLOW_STEP_VALUE &&
       step.kind != CFLOW_STEP_VALUE_AND_DONE) ||
      row.s != 0L) {
    fprintf(stderr,
            "MySQL rejected DDL still reached server step=%d exists=%ld\n",
            (int)step.kind, row.s);
    failed = 1;
    goto cleanup;
  }

  if (step.kind == CFLOW_STEP_VALUE) {
    step = cflow_publisher_resume(&publisher, NULL, &row);
    if (step.kind != CFLOW_STEP_DONE) {
      fprintf(stderr,
              "MySQL DDL guard existence probe expected DONE got=%d\n",
              (int)step.kind);
      failed = 1;
    }
  }

cleanup:
  if (cflow_publisher_valid(&publisher))
    cflow_publisher_destroy(&publisher);
  orm_result_destroy(result);
  orm_query_destroy(query);
  if (transaction != NULL) {
    (void)orm_transaction_rollback(transaction, error);
    orm_transaction_destroy(transaction);
  }
  return failed;
}

/* Drive actual native queries on a production delayed owner Scheduler.
 * WAIT is armed once and resumed only after its real monotonic timer wake.
 * No virtual clock or independent worker advances the driver. */
typedef struct live_async_result {
  orm_async_result_t *operation;
  cflow_waitable waitable;
  const void *owner;
  bool armed, woke, done;
} live_async_result;

static void live_async_wake(void *context) {
  live_async_result *job = context;
  if (job->owner != sync_thread_current_token()) abort();
  job->woke = true;
}

static orm_status_t live_async_start(live_async_result *job,
    orm_connection_t *connection, const orm_async_config_t *config,
    const char *sql, orm_value_t parameter, orm_error_t *error) {
  orm_query_t *query = NULL;
  job->owner = sync_thread_current_token();
  orm_status_t status = orm_raw(connection, orm_view(sql), &query, error);
  if (status == ORM_STATUS_OK)
    status = orm_query_bind(query, parameter, error);
  if (status == ORM_STATUS_OK)
    status = orm_query_start_async_result(query, config, &job->operation, error);
  orm_query_release(query);
  return status;
}

static orm_status_t live_async_progress(live_async_result *job,
    orm_error_t *error) {
  if (job->done || (job->armed && !job->woke)) return ORM_STATUS_OK;
  job->armed = false;
  orm_async_result_step step;
  orm_status_t status = orm_async_result_progress(job->operation, &step, error);
  if (status != ORM_STATUS_OK) return status;
  if (step.kind == ORM_ASYNC_RESULT_DONE) job->done = true;
  if (step.kind == ORM_ASYNC_RESULT_WAIT) {
    job->waitable = step.waitable;
    job->woke = false;
    if (!cflow_waitable_arm(&job->waitable,
            (cflow_waker){live_async_wake, job})) {
      fprintf(stderr, "arm MySQL async result waitable failed\n");
      return ORM_STATUS_INTERNAL_ERROR;
    }
    job->armed = true;
  }
  return ORM_STATUS_OK;
}

static orm_status_t live_async_close(live_async_result *job,
    orm_result_t **result, orm_error_t *error) {
  if (job->armed) cflow_waitable_cancel(&job->waitable);
  orm_status_t status = orm_async_result_close(job->operation, result, error);
  *job = (live_async_result){0};
  return status;
}

static bool live_async_owner_init(cflow_executor *executor,
    cflow_scheduler *scheduler) {
  if (!cflow_executor_owner_init_with_capacity(executor, 2u, NULL, NULL))
    return false;
  if (!cflow_scheduler_owner_bind_delayed(scheduler, executor, 2u, 2u)) {
    cflow_executor_destroy(executor);
    return false;
  }
  return true;
}

static bool live_async_runnable(const live_async_result *job) {
  return job != NULL && job->operation != NULL && !job->done &&
         (!job->armed || job->woke);
}

/* The existing two admitted result operations own at most two timers.
 * Drain one bounded quantum, and sleep only when all remaining work is
 * waiting. The deadline comes from the actual Scheduler, not a synthetic
 * tick or a second polling queue. No sleeping inside a driver callback. */
static bool live_async_drive(cflow_scheduler *scheduler,
    const live_async_result *a, const live_async_result *b) {
  (void)cflow_scheduler_run_until_idle(scheduler, 2u);
  if (live_async_runnable(a) || live_async_runnable(b)) return true;
  if ((!a || !a->operation || a->done) &&
      (!b || !b->operation || b->done)) return true;
  cflow_deadline next;
  if (!cflow_scheduler_owner_next_deadline(scheduler, &next)) {
    fprintf(stderr, "pending MySQL WAIT has no admitted owner deadline\n");
    return false;
  }
  const uint64_t now = hrtime();
  if (next.ns > now) {
    const uint64_t ns = next.ns - now;
    const uint64_t ms = ns / UINT64_C(1000000) +
                        (ns % UINT64_C(1000000) != 0u);
    /* This fixture configures a one-ms poll interval. */
    if (ms > 1u) abort();
    sleep_ms((uint32_t)ms);
  }
  (void)cflow_scheduler_run_until_idle(scheduler, 2u);
  return true;
}

/* TLS setup for a synchronous observer would stall the owner driving the
 * delayed query. Admit at most one probe alongside it on the same scheduler.
 * The fixture account can see its own sessions without PROCESS privileges. */
enum { LIVE_QUERY_MS = 5000, LIVE_SLEEP_SECONDS = 10, LIVE_PROBE_INTERVAL_MS = 25 };

static int live_async_wait_for_server(live_async_result *job,
    orm_connection_t *observer, const char *pattern,
    cflow_scheduler *scheduler, orm_error_t *error) {
  const char *sql =
      "SELECT CAST(COUNT(*) AS SIGNED) AS n FROM information_schema.PROCESSLIST "
      "WHERE ID<>CONNECTION_ID() AND STATE='User sleep' "
      "AND INFO LIKE ?1";
  const orm_async_config_t config = {sizeof(config), scheduler, 1u, LIVE_QUERY_MS};
  live_async_result probe = {0};
  const uint64_t started = cflow_scheduler_now(scheduler);
  uint64_t next_probe = started;
  while (cflow_scheduler_now(scheduler) - started < LIVE_QUERY_MS) {
    if (live_async_progress(job, error) != ORM_STATUS_OK || job->done) break;
    if (!probe.operation && cflow_scheduler_now(scheduler) >= next_probe &&
        live_async_start(&probe, observer, &config, sql, orm_text(pattern), error) != ORM_STATUS_OK)
      break;
    if (probe.operation && live_async_progress(&probe, error) != ORM_STATUS_OK) break;
    if (probe.done) {
      orm_result_t *result = NULL;
      int64_t count = 0;
      orm_status_t status = live_async_close(&probe, &result, error);
      if (status == ORM_STATUS_OK)
        status = orm_result_get_int64(result, 0u, 0u, &count, error);
      orm_result_destroy(result);
      if (status != ORM_STATUS_OK) break;
      if (count > 0) {
        printf("MySQL server observed delayed SELECT after %llu ms\n",
               (unsigned long long)(cflow_scheduler_now(scheduler) - started));
        return 0;
      }
      next_probe = cflow_scheduler_now(scheduler) + LIVE_PROBE_INTERVAL_MS;
    }
    if (!live_async_drive(scheduler, job, &probe)) break;
  }
  fprintf(stderr, "MySQL server did not observe the dispatched delayed SELECT: %s\n",
          error->message);
  if (probe.operation && live_async_close(&probe, NULL, error) != ORM_STATUS_OK)
    fprintf(stderr, "MySQL observer cleanup failed: %s\n", error->message);
  return 1;
}

static int qualify_async_materialized(orm_connection_t *a,
    orm_connection_t *b, orm_error_t *error) {
  cflow_executor executor = {0};
  cflow_scheduler scheduler = {0};
  live_async_result slow = {0}, fast = {0};
  orm_result_t *result = NULL;
  const char *sql = "SELECT n_null,u,b FROM m5_values WHERE id=?1";
  const unsigned char expected[] = {0x00u, 0x7fu, 0xffu};
  const char *stage = "scheduler";
  int failed = 1;
  if (!live_async_owner_init(&executor, &scheduler)) return 1;
  const orm_async_config_t config = {sizeof(config), &scheduler, 1u, 10000u};
  stage = "delayed SELECT dispatch";
  if (live_async_start(&slow, a, &config,
          "SELECT SLEEP(?1) AS turbodb_m3c_slow", orm_i64(LIVE_SLEEP_SECONDS), error) != ORM_STATUS_OK ||
      live_async_wait_for_server(&slow, b, "%turbodb_m3c_slow%", &scheduler, error))
    goto cleanup;

  stage = "independent prepared query while server is sleeping";
  if (live_async_start(&fast, b, &config, sql, orm_i64(1), error) != ORM_STATUS_OK)
    goto cleanup;
  uint64_t until = cflow_scheduler_now(&scheduler) + LIVE_QUERY_MS;
  while (cflow_scheduler_now(&scheduler) < until && !fast.done) {
    if (live_async_progress(&slow, error) != ORM_STATUS_OK || slow.done ||
        live_async_progress(&fast, error) != ORM_STATUS_OK ||
        !live_async_drive(&scheduler, &slow, &fast)) goto cleanup;
  }
  if (!fast.done || slow.done ||
      live_async_close(&fast, &result, error) != ORM_STATUS_OK || !result)
    goto cleanup;
  uint64_t rows = 0u, columns = 0u, u = 0u;
  uint8_t is_null = 0u;
  orm_blob_t blob = {0};
  orm_string_view_t name = {0};
  stage = "dynamic typed row and metadata";
  if (orm_result_row_count(result, &rows, error) != ORM_STATUS_OK || rows != 1u ||
      orm_result_column_count(result, &columns, error) != ORM_STATUS_OK || columns != 3u ||
      orm_result_column_name(result, 2u, &name, error) != ORM_STATUS_OK ||
      !view_equals(name, "b") ||
      orm_result_is_null(result, 0u, 0u, &is_null, error) != ORM_STATUS_OK || !is_null ||
      orm_result_get_uint64(result, 0u, 1u, &u, error) != ORM_STATUS_OK || u != UINT64_MAX ||
      orm_result_get_blob(result, 0u, 2u, &blob, error) != ORM_STATUS_OK ||
      blob.size != sizeof(expected) || memcmp(blob.data, expected, sizeof(expected)))
    goto cleanup;
  orm_result_destroy(result); result = NULL;

  stage = "cancel dispatched slow query and reuse logical connection";
  if (live_async_wait_for_server(&slow, b, "%turbodb_m3c_slow%", &scheduler, error) ||
      live_async_close(&slow, &result, error) != ORM_STATUS_OK || result != NULL ||
      live_async_start(&fast, a, &config, sql, orm_i64(0), error) != ORM_STATUS_OK)
    goto cleanup;
  until = cflow_scheduler_now(&scheduler) + LIVE_QUERY_MS;
  while (cflow_scheduler_now(&scheduler) < until && !fast.done) {
    if (live_async_progress(&fast, error) != ORM_STATUS_OK ||
        !live_async_drive(&scheduler, &fast, NULL)) goto cleanup;
  }
  stage = "empty result metadata after cancellation";
  if (!fast.done || live_async_close(&fast, &result, error) != ORM_STATUS_OK ||
      !result || orm_result_row_count(result, &rows, error) != ORM_STATUS_OK ||
      rows != 0u || orm_result_column_count(result, &columns, error) != ORM_STATUS_OK ||
      columns != 3u ||
      orm_result_column_name(result, 0u, &name, error) != ORM_STATUS_UNSUPPORTED)
    goto cleanup;
  puts("MySQL production owner: observed server WAIT, independent typed result, "
       "cancel/drain, empty metadata and connection reuse");
  failed = 0;
cleanup:
  if (failed) fprintf(stderr, "MySQL async materialized %s failed: %s\n",
                      stage, error->message);
  orm_result_destroy(result);
  orm_error_t cleanup_error; orm_error_init(&cleanup_error);
  if (fast.operation && live_async_close(&fast, NULL, &cleanup_error) != ORM_STATUS_OK)
    failed = 1;
  if (slow.operation && live_async_close(&slow, NULL, &cleanup_error) != ORM_STATUS_OK)
    failed = 1;
  /* Cancellation must retire every admitted timer and ready tombstone
   * before the borrowed Executor and callback storage disappear. */
  (void)cflow_scheduler_run_until_idle(&scheduler, 2u);
  if (!cflow_scheduler_wait_idle(&scheduler)) {
    fprintf(stderr, "MySQL async owner retained pending work after close\n");
    failed = 1;
  }
  cflow_scheduler_destroy(&scheduler);
  cflow_executor_destroy(&executor);
  return failed;
}

/* Run last on datasource A: native deadline failure quarantines the logical
 * connection. This is not a retry or a claim of cancellation before effect. */
static int qualify_async_deadline(orm_connection_t *a,
    orm_connection_t *b, orm_error_t *error) {
  cflow_executor executor = {0};
  cflow_scheduler scheduler = {0};
  live_async_result slow = {0};
  orm_query_t *denied = NULL;
  orm_result_t *result = NULL;
  int failed = 1;
  if (!live_async_owner_init(&executor, &scheduler)) return 1;
  /* Include the remote TLS handshake in the deadline, still strictly shorter
   * than SLEEP so the operation must time out with no result. */
  const orm_async_config_t config = {sizeof(config), &scheduler, 1u, LIVE_QUERY_MS};
  const uint64_t started = cflow_scheduler_now(&scheduler);
  if (live_async_start(&slow, a, &config,
          "SELECT SLEEP(?1) AS turbodb_m3c_timeout", orm_i64(LIVE_SLEEP_SECONDS), error) != ORM_STATUS_OK ||
      live_async_wait_for_server(&slow, b, "%turbodb_m3c_timeout%", &scheduler, error))
    goto cleanup;

  orm_status_t status = ORM_STATUS_OK;
  const uint64_t until = config.timeout_ticks + 500u;
  while (cflow_scheduler_now(&scheduler) - started < until &&
         status == ORM_STATUS_OK && !slow.done) {
    status = live_async_progress(&slow, error);
    if (status == ORM_STATUS_OK && !live_async_drive(&scheduler, &slow, NULL))
      goto cleanup;
  }
  if (status != ORM_STATUS_CONNECTION_ERROR || slow.done ||
      cflow_scheduler_now(&scheduler) - started < config.timeout_ticks ||
      strstr(error->message, "async query deadline expired") == NULL ||
      live_async_close(&slow, &result, error) != ORM_STATUS_OK || result != NULL ||
      orm_raw(a, orm_view("SELECT 1"), &denied, error) != ORM_STATUS_INVALID_STATE ||
      denied != NULL) goto cleanup;
  puts("MySQL production owner: dispatched monotonic deadline, no snapshot, quarantined connection");
  failed = 0;
cleanup:
  if (failed) fprintf(stderr, "MySQL async materialized deadline failed: %s\n", error->message);
  orm_query_destroy(denied);
  orm_result_destroy(result);
  orm_error_t cleanup_error; orm_error_init(&cleanup_error);
  if (slow.operation && live_async_close(&slow, NULL, &cleanup_error) != ORM_STATUS_OK)
    failed = 1;
  /* Cancellation must retire every admitted timer and ready tombstone
   * before the borrowed Executor and callback storage disappear. */
  (void)cflow_scheduler_run_until_idle(&scheduler, 2u);
  if (!cflow_scheduler_wait_idle(&scheduler)) {
    fprintf(stderr, "MySQL async owner retained pending work after close\n");
    failed = 1;
  }
  cflow_scheduler_destroy(&scheduler);
  cflow_executor_destroy(&executor);
  return failed;
}

int main(void) {
  const char *module = getenv("ORM_MYSQL_PLUGIN");
  const char *host = getenv("ORM_MYSQL_HOST");
  const char *port = getenv("ORM_MYSQL_PORT");
  const char *user = getenv("ORM_MYSQL_USER");
  const char *password = getenv("ORM_MYSQL_PASSWORD");
  const char *database_a = getenv("ORM_MYSQL_DATABASE");
  const char *database_b = getenv("ORM_MYSQL_DATABASE_B");
  const char *ca_file = getenv("ORM_MYSQL_CA_FILE");
  const char *server_name = getenv("ORM_MYSQL_SERVER_NAME");
  orm_runtime_config_t runtime_config;
  orm_runtime_t *runtime = NULL;
  orm_driver_load_config_t load;
  orm_connection_t *connection_a = NULL;
  orm_connection_t *connection_b = NULL;
  orm_transaction_t *transaction_a = NULL;
  orm_error_t error;
  int failed = 0;

  if (module == NULL || module[0] == '\0' ||
      host == NULL || host[0] == '\0' ||
      port == NULL || port[0] == '\0' ||
      user == NULL || password == NULL ||
      database_a == NULL || database_a[0] == '\0' ||
      database_b == NULL || database_b[0] == '\0' ||
      ca_file == NULL || ca_file[0] == '\0' ||
      server_name == NULL || server_name[0] == '\0') {
    fprintf(stderr, "MySQL Driver live environment is incomplete\n");
    return 1;
  }

  orm_error_init(&error);
  orm_runtime_config_init(&runtime_config);
  if (fail_status(
          "create MySQL runtime",
          orm_runtime_create(&runtime_config, &runtime, &error),
          ORM_STATUS_OK, &error))
    return 1;

  memset(&load, 0, sizeof(load));
  load.struct_size = (uint32_t)sizeof(load);
  load.abi_version = ORM_RUNTIME_ABI_VERSION;
  load.module_path = orm_view(module);
  load.expected_driver_id = orm_view("drivers/mysql");
  if (fail_status(
          "load MySQL Driver",
          orm_runtime_load_driver(runtime, &load, &error),
          ORM_STATUS_OK, &error)) {
    orm_runtime_release(runtime);
    return 1;
  }

  if (qualify_cancel_lease(
          runtime, host, port, user, password,
          database_a, ca_file, server_name, &error) != 0) {
    failed = 1;
    goto cleanup;
  }

  connection_a = connect_database(
      runtime, host, port, user, password,
      database_a, ca_file, server_name, &error);
  if (connection_a == NULL) {
    fprintf(stderr, "connect MySQL datasource A failed: %s\n", error.message);
    failed = 1;
    goto cleanup;
  }

  connection_b = connect_database(
      runtime, host, port, user, password,
      database_b, ca_file, server_name, &error);
  if (connection_b == NULL) {
    fprintf(stderr, "connect MySQL datasource B failed: %s\n", error.message);
    failed = 1;
    goto cleanup;
  }

  if (read_probe(connection_a, &error) != 0)
    failed = 1;
  if (!failed && fail_status("async MySQL query", orm_test_async_query(connection_a, &error),
                             ORM_STATUS_OK, &error))
    failed = 1;

  if (!failed && qualify_live_values(connection_a, &error) != 0)
    failed = 1;
  if (!failed && qualify_async_materialized(connection_a, connection_b, &error) != 0)
    failed = 1;
  if (!failed && qualify_constraint(connection_a, &error) != 0)
    failed = 1;
  if (!failed &&
      qualify_implicit_commit_guard(connection_a, &error) != 0)
    failed = 1;
  if (!failed &&
      qualify_row_limit(
          runtime, host, port, user, password,
          database_a, ca_file, server_name, &error) != 0)
    failed = 1;

  if (!failed && update_driver_value(connection_a, INT64_C(1), &error) != 0)
    failed = 1;
  if (!failed &&
      (read_driver_value(connection_a, 1L, &error) != 0 ||
       read_driver_value(connection_b, 100L, &error) != 0))
    failed = 1;

  /*
   * A transaction on datasource A must be private to A. While A owns a
   * persistent transaction session, datasource B must still admit and execute
   * its own command through the same loaded Driver module.
   */
  if (!failed &&
      orm_transaction_begin(
          connection_a, ORM_ISOLATION_READ_COMMITTED,
          &transaction_a, &error) != ORM_STATUS_OK) {
    fprintf(stderr, "begin datasource A transaction failed: %s\n",
            error.message);
    failed = 1;
  }

  if (!failed && update_driver_value(connection_b, INT64_C(10), &error) != 0)
    failed = 1;
  if (!failed && read_driver_value(connection_b, 110L, &error) != 0)
    failed = 1;

  if (transaction_a != NULL) {
    if (orm_transaction_rollback(transaction_a, &error) != ORM_STATUS_OK) {
      fprintf(stderr, "rollback datasource A transaction failed: %s\n",
              error.message);
      failed = 1;
    }
    orm_transaction_destroy(transaction_a);
    transaction_a = NULL;
  }

  if (!failed &&
      (read_driver_value(connection_a, 1L, &error) != 0 ||
       read_driver_value(connection_b, 110L, &error) != 0))
    failed = 1;

  /*
   * Structured CRUD is lowered only inside the MySQL Driver. It must use the
   * same prepared binary command/cursor path as RAW SQL and preserve datasource
   * isolation under one loaded Driver module.
   */
  if (!failed &&
      (structured_insert(connection_a, INT64_C(1), INT64_C(41), &error) != 0 ||
       structured_insert(connection_b, INT64_C(1), INT64_C(141), &error) != 0))
    failed = 1;
  if (!failed &&
      (structured_read(connection_a, INT64_C(1), 41L, 1, &error) != 0 ||
       structured_read(connection_b, INT64_C(1), 141L, 1, &error) != 0))
    failed = 1;

  const orm_key_part_t item_key = orm_key_part(orm_view("id"), orm_i64(1));
  const orm_test_counter counter = {
      orm_view("structured_items"), &item_key, 1, orm_view("s"), orm_view("note"), 41};
  if (!failed && orm_test_guarded_update(connection_a, &counter, &error) != ORM_STATUS_OK)
    failed = 1;

  if (!failed &&
      orm_transaction_begin(
          connection_a, ORM_ISOLATION_READ_COMMITTED,
          &transaction_a, &error) != ORM_STATUS_OK) {
    fprintf(stderr,
            "begin structured MySQL transaction failed: %s\n",
            error.message);
    failed = 1;
  }
  if (!failed) {
    orm_query_t *tx_query = NULL;
    uint64_t tx_affected = 0u;
    if (orm_update(
            connection_a, orm_view("structured_items"),
            &tx_query, &error) != ORM_STATUS_OK ||
        orm_query_set(
            tx_query, orm_view("s"), orm_i64(99), &error) !=
            ORM_STATUS_OK ||
        orm_query_where(
            tx_query, orm_view("id"), ORM_COMPARE_EQUAL,
            orm_i64(1), &error) != ORM_STATUS_OK ||
        run_command_in_transaction(
            tx_query, transaction_a, &error,
            &tx_affected) != 0 ||
        tx_affected != UINT64_C(1)) {
      fprintf(stderr,
              "structured transaction UPDATE failed affected=%llu message=%s\n",
              (unsigned long long)tx_affected, error.message);
      failed = 1;
    }
    orm_query_destroy(tx_query);
  }
  if (transaction_a != NULL) {
    if (orm_transaction_rollback(
            transaction_a, &error) != ORM_STATUS_OK) {
      fprintf(stderr,
              "rollback structured MySQL transaction failed: %s\n",
              error.message);
      failed = 1;
    }
    orm_transaction_destroy(transaction_a);
    transaction_a = NULL;
  }
  if (!failed &&
      structured_read(
          connection_a, INT64_C(1), 41L, 1, &error) != 0)
    failed = 1;

  if (!failed &&
      qualify_transaction_rows(connection_a, &error) != 0)
    failed = 1;

  if (!failed &&
      structured_update(
          connection_a, INT64_C(1), INT64_C(42), &error) != 0)
    failed = 1;
  if (!failed &&
      (structured_read(connection_a, INT64_C(1), 42L, 1, &error) != 0 ||
       structured_read(connection_b, INT64_C(1), 141L, 1, &error) != 0))
    failed = 1;
  if (!failed &&
      structured_delete(connection_a, INT64_C(1), &error) != 0)
    failed = 1;
  if (!failed &&
      (structured_read(connection_a, INT64_C(1), 0L, 0, &error) != 0 ||
       structured_read(connection_b, INT64_C(1), 141L, 1, &error) != 0))
    failed = 1;

  if (!failed && qualify_async_deadline(connection_a, connection_b, &error) != 0)
    failed = 1;

  orm_error_init(&error);
  if (orm_runtime_close(runtime, &error) != ORM_STATUS_BUSY) {
    fprintf(stderr,
            "two live MySQL connections did not retain Plugin leases: %s\n",
            error.message);
    failed = 1;
  }

  orm_disconnect(connection_a);
  connection_a = NULL;

  orm_error_init(&error);
  if (orm_runtime_close(runtime, &error) != ORM_STATUS_BUSY) {
    fprintf(stderr,
            "datasource B did not retain its independent Plugin lease: %s\n",
            error.message);
    failed = 1;
  }
  if (!failed && read_driver_value(connection_b, 110L, &error) != 0)
    failed = 1;

cleanup:
  if (transaction_a != NULL) {
    (void)orm_transaction_rollback(transaction_a, &error);
    orm_transaction_destroy(transaction_a);
  }
  orm_disconnect(connection_b);
  orm_disconnect(connection_a);
  connection_b = NULL;
  connection_a = NULL;

  orm_error_init(&error);
  if (runtime != NULL &&
      orm_runtime_close(runtime, &error) != ORM_STATUS_OK) {
    fprintf(stderr, "close MySQL runtime failed: %s\n", error.message);
    failed = 1;
  }
  orm_runtime_release(runtime);
  return failed;
}
