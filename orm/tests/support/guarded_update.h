#ifndef ORM_TEST_GUARDED_UPDATE_H
#define ORM_TEST_GUARDED_UPDATE_H

#include <orm.h>
#include <stdio.h>
#include <string.h>

/* Borrow the row seeded by each live driver test. Its counter is a signed BIGINT. */
typedef struct orm_test_counter {
  vstr table;
  const orm_key_part_t *key;
  uint32_t key_count;
  vstr counter;
  vstr note;
  int64_t initial;
} orm_test_counter;

static orm_status_t orm_test_adjust(orm_connection_t *db, orm_transaction_t *tx,
    const orm_test_counter *row, orm_assignment_op_t op, int64_t amount,
    uint64_t expected, orm_error_t *error) {
  orm_query_t *query = NULL;
  orm_result_t *result = NULL;
  uint64_t affected = 0;
  orm_status_t status = orm_update(db, row->table, &query, error);
  if (status == ORM_STATUS_OK)
    status = orm_query_where_key(query, row->key, row->key_count, error);
  if (status == ORM_STATUS_OK && op == ORM_ASSIGN_SUBTRACT)
    status = orm_query_where(query, row->counter, ORM_COMPARE_GREATER_EQUAL, orm_i64(amount), error);
  if (status == ORM_STATUS_OK)
    status = orm_query_set(query, row->note, orm_text(op == ORM_ASSIGN_ADD ? "added" : "debited"), error);
  if (status == ORM_STATUS_OK)
    status = orm_query_adjust(query, row->counter, op, orm_i64(amount), error);
  if (status == ORM_STATUS_OK)
    status = orm_query_execute_in_transaction(query, tx, &result, error);
  if (status == ORM_STATUS_OK)
    status = orm_result_affected_rows(result, &affected, error);
  if (status == ORM_STATUS_OK && affected != expected) {
    fprintf(stderr, "guarded UPDATE expected %llu affected rows, got %llu\n",
            (unsigned long long)expected, (unsigned long long)affected);
    status = ORM_STATUS_INTERNAL_ERROR;
  }
  orm_result_destroy(result);
  orm_query_destroy(query);
  return status;
}

static orm_status_t orm_test_counter_read(orm_connection_t *db, orm_transaction_t *tx,
    const orm_test_counter *row, orm_error_t *error) {
  orm_query_t *query = NULL;
  orm_result_t *result = NULL;
  int64_t value = 0;
  vstr note = {0};
  orm_status_t status = orm_query_create(db, row->table, &query, error);
  if (status == ORM_STATUS_OK) status = orm_query_add_column(query, row->counter, error);
  if (status == ORM_STATUS_OK && tx) status = orm_query_add_column(query, row->note, error);
  if (status == ORM_STATUS_OK) status = orm_query_where_key(query, row->key, row->key_count, error);
  if (status == ORM_STATUS_OK)
    status = tx ? orm_query_execute_in_transaction(query, tx, &result, error)
                : orm_query_execute(query, &result, error);
  if (status == ORM_STATUS_OK) status = orm_result_get_int64(result, 0, 0, &value, error);
  if (status == ORM_STATUS_OK && tx) status = orm_result_get_text(result, 0, 1, &note, error);
  if (status == ORM_STATUS_OK && (value != (tx ? 0 : row->initial) ||
      (tx && (note.len != 7 || memcmp(note.data, "debited", 7) != 0)))) {
    fprintf(stderr, "guarded UPDATE value or note mismatch %s rollback\n", tx ? "before" : "after");
    status = ORM_STATUS_INTERNAL_ERROR;
  }
  orm_result_destroy(result);
  orm_query_destroy(query);
  return status;
}

static orm_status_t orm_test_guarded_update(orm_connection_t *db,
    const orm_test_counter *row, orm_error_t *error) {
  orm_transaction_t *tx = NULL;
  if (row->initial < 0 || row->initial > INT64_MAX - 3) return ORM_STATUS_OUT_OF_RANGE;
  orm_status_t status = orm_transaction_begin(db, ORM_ISOLATION_READ_COMMITTED, &tx, error);
  if (status != ORM_STATUS_OK) return status;
  status = orm_test_adjust(db, tx, row, ORM_ASSIGN_ADD, 3, 1, error);
  if (status == ORM_STATUS_OK)
    status = orm_test_adjust(db, tx, row, ORM_ASSIGN_SUBTRACT, row->initial + 3, 1, error);
  if (status == ORM_STATUS_OK)
    status = orm_test_adjust(db, tx, row, ORM_ASSIGN_SUBTRACT, 1, 0, error);
  if (status == ORM_STATUS_OK) status = orm_test_counter_read(db, tx, row, error);
  const orm_status_t rollback = orm_transaction_rollback(tx, status == ORM_STATUS_OK ? error : NULL);
  orm_transaction_destroy(tx);
  if (status == ORM_STATUS_OK) status = rollback;
  if (status == ORM_STATUS_OK) status = orm_test_counter_read(db, NULL, row, error);
  if (status == ORM_STATUS_OK)
    puts("guarded UPDATE passed: mixed SET, addition, subtraction, zero matches and rollback");
  else
    fprintf(stderr, "guarded UPDATE failed (%d): %s\n", (int)status, error->message);
  return status;
}

#endif
