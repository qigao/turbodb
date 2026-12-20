#include <orm.h>
#include <tinytest.h>

static orm_connection_t *open_sqlite(orm_error_t *error) {
  orm_config_t config;
  orm_option_t filename;
  orm_connection_t *connection = NULL;
  orm_config(&config);
  filename.keyword = orm_view("filename");
  filename.value = orm_view(":memory:");
  config.driver = orm_view("sqlite");
  config.options = &filename;
  config.option_count = 1u;
  check_equal(orm_connect(&config, &connection, error), ORM_STATUS_OK);
  check_not_null(connection);
  return connection;
}

static void execute_command(orm_connection_t *connection, const char *sql,
                            orm_error_t *error) {
  orm_query_t *query = NULL;
  cflow_publisher publisher = {0};
  orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
  check_equal(orm_raw(connection, orm_view(sql), &query, error), ORM_STATUS_OK);
  check_equal(orm_query_open_command_flow(query, &publisher, error), ORM_STATUS_OK);
  check_equal(cflow_publisher_resume(&publisher, NULL, &result).kind,
              CFLOW_STEP_VALUE_AND_DONE);
  cflow_publisher_destroy(&publisher);
  orm_query_destroy(query);
}

spec("ORM public retained ownership") {
  it("copies adjustments and rejects invalid operands without changing the pending UPDATE") {
    orm_error_t error;
    orm_error_init(&error);
    orm_connection_t *connection = open_sqlite(&error);
    orm_query_t *query = NULL;
    orm_result_t *result = NULL;
    uint64_t changed = 0;
    execute_command(connection, "create table items(n integer check(n between 1 and 3))", &error);
    execute_command(connection, "insert into items values(1)", &error);
    check_equal(orm_query_adjust(NULL, VSTR_LIT("n"), ORM_ASSIGN_ADD, orm_i64(2), &error),
                ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_update(connection, VSTR_LIT("items"), &query, &error), ORM_STATUS_OK);
    const vstr name = VSTR_LIT("n");
    check_equal(orm_query_adjust(query, name, ORM_ASSIGN_SET, orm_i64(1), &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_query_adjust(query, name, 99, orm_i64(1), &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_query_adjust(query, name, ORM_ASSIGN_ADD, orm_null(), &error), ORM_STATUS_NULL_VALUE);
    check_equal(orm_query_adjust(query, name, ORM_ASSIGN_ADD, orm_bool(1), &error), ORM_STATUS_TYPE_ERROR);
    check_equal(orm_query_adjust(query, name, ORM_ASSIGN_ADD, orm_text("2"), &error), ORM_STATUS_TYPE_ERROR);
    check_equal(orm_query_adjust(query, name, ORM_ASSIGN_ADD, orm_u64(0), &error), ORM_STATUS_OUT_OF_RANGE);
    check_equal(orm_query_adjust(query, name, ORM_ASSIGN_SUBTRACT, orm_i64(-1), &error), ORM_STATUS_OUT_OF_RANGE);
    orm_value_t bad = orm_i64(1);
    bad.reserved = 1;
    check_equal(orm_query_adjust(query, name, ORM_ASSIGN_ADD, bad, &error), ORM_STATUS_ABI_MISMATCH);
    check_equal(orm_query_adjust(query, VSTR_LIT("items.n"), ORM_ASSIGN_ADD, orm_i64(1), &error),
                ORM_STATUS_INVALID_ARGUMENT);
    char column[] = "n";
    check_equal(orm_query_adjust(query, orm_view(column), ORM_ASSIGN_ADD, orm_i64(2), &error), ORM_STATUS_OK);
    column[0] = 'x';
    check_equal(orm_query_set(query, VSTR_LIT("N"), orm_i64(1), &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_query_execute(query, &result, &error), ORM_STATUS_INVALID_STATE);
    check_equal(orm_query_where(query, name, ORM_COMPARE_EQUAL, orm_i64(1), &error), ORM_STATUS_OK);
    for (uint64_t i = 0; i < 2; ++i) {
      check_equal(orm_query_execute(query, &result, &error), ORM_STATUS_OK);
      check_equal(orm_result_affected_rows(result, &changed, &error), ORM_STATUS_OK);
      check_equal(changed, UINT64_C(1) - i);
      orm_result_destroy(result);
      result = NULL;
    }
    orm_query_destroy(query);
    check_equal(orm_connection_close(connection, &error), ORM_STATUS_OK);
    orm_connection_release(connection);
  }

  it("refuses unscoped execution and releases the query for a complete key") {
    orm_error_t error;
    orm_query_t *query = NULL;
    orm_result_t *result = NULL;
    cflow_publisher publisher = {0};
    uint64_t affected = 0u;
    orm_error_init(&error);
    orm_connection_t *connection = open_sqlite(&error);
    execute_command(connection, "create table items(id integer primary key, score integer)", &error);
    execute_command(connection, "insert into items values(1,10),(2,20)", &error);
    check_equal(orm_update(connection, VSTR_LIT("items"), &query, &error), ORM_STATUS_OK);
    check_equal(orm_query_set(query, VSTR_LIT("score"), orm_i64(30), &error), ORM_STATUS_OK);
    check_equal(orm_query_execute(query, &result, &error), ORM_STATUS_INVALID_STATE);
    check_null(result);
    check_equal(error.status, ORM_STATUS_INVALID_STATE);
    check_contains(error.message, "all_rows");
    check_equal(orm_query_open_command_flow(query, &publisher, &error), ORM_STATUS_INVALID_STATE);
    check_false(cflow_publisher_valid(&publisher));
    const orm_key_part_t key = orm_key_part(VSTR_LIT("id"), orm_i64(1));
    check_equal(orm_query_where_key(query, &key, 1u, &error), ORM_STATUS_OK);
    check_equal(orm_query_all_rows(query, &error), ORM_STATUS_INVALID_STATE);
    check_equal(orm_query_execute(query, &result, &error), ORM_STATUS_OK);
    check_equal(orm_result_affected_rows(result, &affected, &error), ORM_STATUS_OK);
    check_equal(affected, UINT64_C(1));
    orm_result_destroy(result);
    orm_query_destroy(query);
    check_equal(orm_connection_close(connection, &error), ORM_STATUS_OK);
    orm_connection_release(connection);
  }

  it("keeps an explicit all-rows scope on a transaction command and honors rollback") {
    orm_error_t error;
    orm_query_t *query = NULL;
    orm_result_t *result = NULL;
    orm_transaction_t *tx = NULL;
    cflow_publisher publisher = {0};
    orm_command_result_t command = ORM_COMMAND_RESULT_INIT;
    uint64_t affected = 0u;
    orm_error_init(&error);
    orm_connection_t *connection = open_sqlite(&error);
    execute_command(connection, "create table items(id integer primary key)", &error);
    execute_command(connection, "insert into items values(1),(2)", &error);
    check_equal(orm_transaction_begin(connection, ORM_ISOLATION_SERIALIZABLE, &tx, &error),
                ORM_STATUS_OK);
    check_equal(orm_delete(connection, VSTR_LIT("items"), &query, &error), ORM_STATUS_OK);
    check_equal(orm_query_execute_in_transaction(query, tx, &result, &error), ORM_STATUS_INVALID_STATE);
    check_null(result);
    check_equal(orm_query_open_command_flow_in_transaction(query, tx, &publisher, &error),
                ORM_STATUS_INVALID_STATE);
    check_false(cflow_publisher_valid(&publisher));
    check_equal(orm_query_all_rows(query, &error), ORM_STATUS_OK);
    check_equal(error.status, ORM_STATUS_OK);
    check_equal(error.message[0], '\0');
    check_equal(orm_query_all_rows(query, NULL), ORM_STATUS_OK);
    check_equal(orm_query_where(query, VSTR_LIT("id"), ORM_COMPARE_EQUAL, orm_i64(1), &error),
                ORM_STATUS_INVALID_STATE);
    check_equal(orm_query_execute_in_transaction(query, tx, &result, &error), ORM_STATUS_OK);
    check_equal(orm_result_affected_rows(result, &affected, &error), ORM_STATUS_OK);
    check_equal(affected, UINT64_C(2));
    orm_result_destroy(result);
    check_equal(orm_transaction_rollback(tx, &error), ORM_STATUS_OK);
    orm_transaction_release(tx);
    check_equal(orm_query_open_command_flow(query, &publisher, &error), ORM_STATUS_OK);
    check_equal(orm_query_all_rows(query, &error), ORM_STATUS_BUSY);
    check_equal(cflow_publisher_resume(&publisher, NULL, &command).kind, CFLOW_STEP_VALUE_AND_DONE);
    check_equal(command.affected_rows, UINT64_C(2));
    cflow_publisher_destroy(&publisher);
    check_equal(orm_query_close(query, &error), ORM_STATUS_OK);
    check_equal(orm_query_all_rows(query, &error), ORM_STATUS_INVALID_STATE);
    orm_query_release(query);
    check_equal(orm_connection_close(connection, &error), ORM_STATUS_OK);
    orm_connection_release(connection);
  }

  it("returns BUSY from checked close until an admitted Publisher leaves") {
    orm_error_t error;
    orm_connection_t *connection;
    orm_query_t *query = NULL;
    cflow_publisher publisher = {0};
    orm_command_result_t result = ORM_COMMAND_RESULT_INIT;

    orm_error_init(&error);
    connection = open_sqlite(&error);
    check_equal(orm_raw(connection, orm_view("create table owner_gate(id integer)"),
                        &query, &error), ORM_STATUS_OK);
    check_equal(orm_query_open_command_flow(query, &publisher, &error),
                ORM_STATUS_OK);

    check_equal(orm_query_close(query, &error), ORM_STATUS_BUSY);
    check_equal(error.status, ORM_STATUS_BUSY);
    check_equal(orm_connection_close(connection, &error), ORM_STATUS_BUSY);
    check_equal(error.status, ORM_STATUS_BUSY);
    check_equal(orm_connection_check(connection, &error), ORM_STATUS_OK);
    check_equal(error.status, ORM_STATUS_OK);
    check_equal(error.message[0], '\0');

    check_equal(cflow_publisher_resume(&publisher, NULL, &result).kind,
                CFLOW_STEP_VALUE_AND_DONE);
    cflow_publisher_destroy(&publisher);

    check_equal(orm_query_close(query, &error), ORM_STATUS_OK);
    check_equal(orm_query_close(query, &error), ORM_STATUS_OK);
    orm_query_release(query);

    check_equal(orm_connection_close(connection, &error), ORM_STATUS_OK);
    check_equal(orm_connection_check(connection, &error), ORM_STATUS_INVALID_STATE);
    check_equal(error.status, ORM_STATUS_INVALID_STATE);
    check_contains(error.message, "not open");
    check_equal(orm_connection_check(connection, NULL), ORM_STATUS_INVALID_STATE);
    check_equal(orm_connection_close(connection, &error), ORM_STATUS_OK);
    orm_connection_release(connection);
  }

  it("keeps a Publisher alive after legacy query destroy releases its caller hold") {
    orm_error_t error;
    orm_connection_t *connection;
    orm_query_t *query = NULL;
    cflow_publisher publisher = {0};
    orm_command_result_t result = ORM_COMMAND_RESULT_INIT;

    orm_error_init(&error);
    connection = open_sqlite(&error);
    check_equal(orm_raw(connection, orm_view("create table early_destroy(id integer)"),
                        &query, &error), ORM_STATUS_OK);
    check_equal(orm_query_open_command_flow(query, &publisher, &error),
                ORM_STATUS_OK);

    orm_query_destroy(query);
    query = NULL;

    check_equal(cflow_publisher_resume(&publisher, NULL, &result).kind,
                CFLOW_STEP_VALUE_AND_DONE);
    cflow_publisher_destroy(&publisher);

    check_equal(orm_connection_close(connection, &error), ORM_STATUS_OK);
    orm_connection_release(connection);
  }

  it("retains a connection across legacy disconnect and releases it explicitly") {
    orm_error_t error;
    orm_connection_t *connection;
    orm_query_t *query = NULL;

    orm_error_init(&error);
    connection = open_sqlite(&error);
    check_equal(orm_connection_retain(connection), ORM_STATUS_OK);
    orm_disconnect(connection);

    check_equal(orm_raw(connection, orm_view("select 1"), &query, &error),
                ORM_STATUS_OK);
    orm_query_destroy(query);

    check_equal(orm_connection_close(connection, &error), ORM_STATUS_OK);
    orm_connection_release(connection);
  }

  it("keeps transaction checked close BUSY through an active Publisher") {
    orm_error_t error;
    orm_connection_t *connection;
    orm_transaction_t *transaction = NULL;
    orm_query_t *query = NULL;
    cflow_publisher publisher = {0};
    orm_command_result_t result = ORM_COMMAND_RESULT_INIT;

    orm_error_init(&error);
    connection = open_sqlite(&error);
    execute_command(connection, "create table tx_owner(id integer)", &error);
    check_equal(orm_transaction_begin(connection, ORM_ISOLATION_SERIALIZABLE,
                                      &transaction, &error), ORM_STATUS_OK);
    check_equal(orm_transaction_check(transaction, NULL, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_transaction_check(NULL, connection, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(error.status, ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_transaction_check(transaction, connection, NULL), ORM_STATUS_OK);
    check_equal(orm_raw(connection, orm_view("insert into tx_owner values(7)"),
                        &query, &error), ORM_STATUS_OK);
    check_equal(orm_query_open_command_flow_in_transaction(
                    query, transaction, &publisher, &error),
                ORM_STATUS_OK);

    check_equal(orm_transaction_close(transaction, &error), ORM_STATUS_BUSY);
    check_equal(orm_transaction_check(transaction, connection, &error), ORM_STATUS_OK);
    check_equal(error.status, ORM_STATUS_OK);
    check_equal(error.message[0], '\0');
    check_equal(cflow_publisher_resume(&publisher, NULL, &result).kind,
                CFLOW_STEP_VALUE_AND_DONE);
    cflow_publisher_destroy(&publisher);
    orm_query_destroy(query);

    check_equal(orm_transaction_rollback(transaction, &error), ORM_STATUS_OK);
    check_equal(orm_transaction_check(transaction, connection, &error), ORM_STATUS_INVALID_STATE);
    check_equal(error.status, ORM_STATUS_INVALID_STATE);
    check_contains(error.message, "not active");
    check_equal(orm_transaction_close(transaction, &error), ORM_STATUS_OK);
    check_equal(orm_transaction_check(transaction, connection, NULL), ORM_STATUS_INVALID_STATE);
    orm_transaction_release(transaction);
    check_equal(orm_connection_close(connection, &error), ORM_STATUS_OK);
    orm_connection_release(connection);
  }

  it("reports invalid public check, retain and close arguments without aborting") {
    orm_error_t error;
    orm_error_init(&error);
    check_equal(orm_connection_check(NULL, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(error.status, ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_connection_retain(NULL), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_query_retain(NULL), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_query_all_rows(NULL, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_transaction_retain(NULL), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_connection_close(NULL, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(error.status, ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_query_close(NULL, &error), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(orm_transaction_close(NULL, &error), ORM_STATUS_INVALID_ARGUMENT);
  }
}
