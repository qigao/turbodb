#include "cursor.h"
#include "orm_async_wait.h"
#include "orm_internal.h"
#include "orm_text_token.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct mysql_cursor_state_t {
  mysql_async_source async;
  mysql_cursor_async_owner async_owner;
  orm_async_wait wait;
  mysql_cursor_source_t source;
  mysql_cursor_row_store_t rows;
  mysql_cursor_config_t config;
  uint64_t result_rows;
  uint64_t result_bytes;
  int cancel_requested;
  int terminal;
  char error_message[ORM_C_ERROR_MESSAGE_CAPACITY];
  size_t projection_size;
  unsigned char *integer_sums;
} mysql_cursor_state_t;

static void mysql_cursor_set_error(
    orm_error_t *error, orm_status_t status, const char *message) {
  if (error == NULL || error->struct_size < sizeof(*error))
    return;
  error->status = status;
  (void)snprintf(error->message, sizeof(error->message), "%s",
                 status == ORM_STATUS_OK
                     ? ""
                     : (message != NULL ? message
                                        : "MySQL cursor error"));
}

static orm_status_t mysql_cursor_allocate(const mysql_cursor_config_t *config,
    mysql_cursor_state_t **out, orm_error_t *error) {
  const orm_query_plan *plan = config->projection;
  const size_t count = plan && orm_plan_aggregated(plan) ? vec_size(&plan->columns) : 0u;
  if (count > config->max_columns || count > SIZE_MAX - sizeof(mysql_cursor_state_t)) {
    mysql_cursor_set_error(error, ORM_STATUS_LIMIT_EXCEEDED, "MySQL projection exceeds bounds");
    return ORM_STATUS_LIMIT_EXCEEDED;
  }
  mysql_cursor_state_t *state = calloc(1u, sizeof(*state) + count);
  if (!state) {
    mysql_cursor_set_error(error, ORM_STATUS_OUT_OF_MEMORY, "allocate MySQL cursor");
    return ORM_STATUS_OUT_OF_MEMORY;
  }
  state->config = *config;
  state->config.projection = NULL;
  state->projection_size = count;
  state->integer_sums = (unsigned char *)(state + 1);
  for (size_t i = 0; i < count; ++i) {
    const orm_select_column *item = vec_at_const(&plan->columns, i);
    state->integer_sums[i] = item->function == ORM_AGG_SUM_INT64;
  }
  *out = state;
  return ORM_STATUS_OK;
}

/* SUM(integer) arrives as exact decimal bytes. Keep ordinary DECIMAL fields
 * as text and reject out-of-range sums before publishing the row. */
static orm_status_t mysql_cursor_convert_sums(mysql_cursor_state_t *state) {
  if (state->projection_size && state->projection_size != state->rows.column_count)
    return ORM_STATUS_TYPE_ERROR;
  for (size_t i = 0; i < state->projection_size; ++i) {
    if (!state->integer_sums[i]) continue;
    mysql_binary_value_t *value = &state->rows.values[i];
    if (value->kind == MYSQL_BINARY_VALUE_NULL || value->kind == MYSQL_BINARY_VALUE_SINT64)
      continue;
    if (value->kind != MYSQL_BINARY_VALUE_BYTES ||
        (value->mysql_type != MYSQL_FIELD_TYPE_NEWDECIMAL && value->mysql_type != MYSQL_FIELD_TYPE_DECIMAL))
      return ORM_STATUS_TYPE_ERROR;
    cserde_token token;
    if (orm_text_token_sint(value->data.bytes.data, value->data.bytes.length, &token) != CSERDE_OK)
      return ORM_STATUS_OUT_OF_RANGE;
    value->kind = MYSQL_BINARY_VALUE_SINT64;
    value->data.sint64_value = token.value.sint;
  }
  return ORM_STATUS_OK;
}

static int mysql_cursor_source_valid(const mysql_cursor_source_t *source) {
  return source != NULL && source->context != NULL &&
         source->ops != NULL &&
         source->ops->struct_size >= sizeof(*source->ops) &&
         source->ops->abi_version == MYSQL_CURSOR_SOURCE_OPS_ABI_VERSION &&
         source->ops->next != NULL &&
         source->ops->cancel != NULL &&
         source->ops->destroy != NULL;
}

static orm_status_t mysql_cursor_session_status(
    mysql_session_status_t status) {
  switch (status) {
    case MYSQL_SESSION_INVALID:
      return ORM_STATUS_INVALID_ARGUMENT;
    case MYSQL_SESSION_INVALID_STATE:
      return ORM_STATUS_INVALID_STATE;
    case MYSQL_SESSION_IO:
    case MYSQL_SESSION_AUTH:
    case MYSQL_SESSION_TIMEOUT:
      return ORM_STATUS_CONNECTION_ERROR;
    case MYSQL_SESSION_PROTOCOL:
      return ORM_STATUS_DATASTORE_ERROR;
    case MYSQL_SESSION_COMMIT_UNKNOWN:
      return ORM_STATUS_COMMIT_UNKNOWN;
    case MYSQL_SESSION_OK:
      return ORM_STATUS_OK;
    default:
      return ORM_STATUS_INTERNAL_ERROR;
  }
}

static orm_status_t mysql_cursor_wire_status(
    mysql_wire_status_t status) {
  switch (status) {
    case MYSQL_WIRE_STATUS_LIMIT:
      return ORM_STATUS_LIMIT_EXCEEDED;
    case MYSQL_WIRE_STATUS_OK:
      return ORM_STATUS_OK;
    case MYSQL_WIRE_STATUS_NEED_MORE:
    case MYSQL_WIRE_STATUS_INVALID:
    case MYSQL_WIRE_STATUS_SEQUENCE:
    default:
      return ORM_STATUS_DATASTORE_ERROR;
  }
}

static orm_row_cursor_step mysql_cursor_next(
    void *context, cserde_reader *out_row) {
  mysql_cursor_state_t *state = (mysql_cursor_state_t *)context;
  orm_row_cursor_step result = ORM_ROW_CURSOR_STEP_INIT;
  mysql_cursor_source_step_t source_step;
  mysql_wire_status_t wire_status;
  cserde_status reader_status;

  if (state == NULL || out_row == NULL) {
    result.kind = ORM_ROW_CURSOR_ERROR;
    result.status = ORM_STATUS_INVALID_ARGUMENT;
    result.message = "invalid MySQL cursor resume";
    return result;
  }

  if (state->terminal)
    return result;

  if (state->async.context != NULL) {
    if (orm_async_wait_expired(&state->wait)) return orm_async_wait_step(&state->wait);
    mysql_async_step native = mysql_session_async_next(&state->async);
    if (native.kind == MYSQL_ASYNC_METADATA) {
      wire_status = mysql_cursor_row_store_init(&state->rows, native.columns,
          native.column_count, state->config.max_columns,
          state->config.max_metadata_bytes, state->config.max_row_bytes);
      if (wire_status != MYSQL_WIRE_STATUS_OK) {
        result.kind = ORM_ROW_CURSOR_ERROR;
        result.status = mysql_cursor_wire_status(wire_status);
        result.message = "invalid async MySQL metadata or bounds";
        return result;
      }
      native = mysql_session_async_next(&state->async);
    }
    if (native.kind == MYSQL_ASYNC_WAIT) return orm_async_wait_step(&state->wait);
    source_step = (mysql_cursor_source_step_t){
        native.kind == MYSQL_ASYNC_ROW ? MYSQL_CURSOR_SOURCE_ROW :
        native.kind == MYSQL_ASYNC_DONE ? MYSQL_CURSOR_SOURCE_DONE : MYSQL_CURSOR_SOURCE_ERROR,
        native.status, native.message, native.row, native.row_size};
  } else {
    source_step = state->source.ops->next(state->source.context);
  }
  switch (source_step.kind) {
    case MYSQL_CURSOR_SOURCE_DONE:
      state->terminal = 1;
      result.kind = ORM_ROW_CURSOR_DONE;
      return result;

    case MYSQL_CURSOR_SOURCE_ERROR:
      state->terminal = 1;
      result.kind = ORM_ROW_CURSOR_ERROR;
      result.status = source_step.status != MYSQL_SESSION_OK
                          ? mysql_cursor_session_status(source_step.status)
                          : ORM_STATUS_DATASTORE_ERROR;
      result.message = source_step.message != NULL
                           ? source_step.message
                           : "iterate MySQL result source";
      return result;

    case MYSQL_CURSOR_SOURCE_ROW:
      break;

    default:
      state->terminal = 1;
      result.kind = ORM_ROW_CURSOR_ERROR;
      result.status = ORM_STATUS_INTERNAL_ERROR;
      result.message = "MySQL source returned an invalid step";
      return result;
  }

  if (source_step.row == NULL || source_step.row_size == 0u) {
    state->terminal = 1;
    result.kind = ORM_ROW_CURSOR_ERROR;
    result.status = ORM_STATUS_DATASTORE_ERROR;
    result.message = "MySQL source returned an empty row";
    return result;
  }

  if (state->result_rows >= state->config.max_result_rows ||
      (uint64_t)source_step.row_size > state->config.max_result_bytes ||
      state->result_bytes > state->config.max_result_bytes ||
      (uint64_t)source_step.row_size >
          state->config.max_result_bytes - state->result_bytes) {
    state->terminal = 1;
    result.kind = ORM_ROW_CURSOR_ERROR;
    result.status = ORM_STATUS_LIMIT_EXCEEDED;
    result.message = "MySQL result exceeds configured bounds";
    return result;
  }

  wire_status = mysql_cursor_row_store_load(
      &state->rows, source_step.row, source_step.row_size);
  if (wire_status != MYSQL_WIRE_STATUS_OK) {
    state->terminal = 1;
    result.kind = ORM_ROW_CURSOR_ERROR;
    result.status = mysql_cursor_wire_status(wire_status);
    result.message = wire_status == MYSQL_WIRE_STATUS_LIMIT
                         ? "MySQL row exceeds configured bound"
                         : "invalid MySQL binary row";
    return result;
  }

  result.status = mysql_cursor_convert_sums(state);
  if (result.status != ORM_STATUS_OK) {
    state->terminal = 1;
    result.kind = ORM_ROW_CURSOR_ERROR;
    result.message = "invalid MySQL integer aggregate result";
    return result;
  }
  reader_status = mysql_cursor_row_store_reader(&state->rows, out_row);
  if (reader_status != CSERDE_OK) {
    state->terminal = 1;
    result.kind = ORM_ROW_CURSOR_ERROR;
    result.status = ORM_STATUS_INTERNAL_ERROR;
    result.message = "initialize MySQL row reader";
    return result;
  }

  ++state->result_rows;
  state->result_bytes += (uint64_t)source_step.row_size;
  result.kind = ORM_ROW_CURSOR_ROW;
  return result;
}

static void mysql_cursor_cancel(void *context) {
  mysql_cursor_state_t *state = (mysql_cursor_state_t *)context;
  if (state == NULL || state->terminal || state->cancel_requested)
    return;
  state->cancel_requested = 1;
  if (state->async.context != NULL) {
    orm_async_wait_destroy(&state->wait);
    mysql_session_async_cancel(&state->async);
    state->terminal = 1;
  } else state->source.ops->cancel(state->source.context);
}

static void mysql_cursor_destroy(void *context) {
  mysql_cursor_state_t *state = (mysql_cursor_state_t *)context;
  if (state == NULL)
    return;
  orm_async_wait_destroy(&state->wait);
  mysql_session_async_destroy(&state->async);
  if (state->async_owner.release != NULL)
    state->async_owner.release(state->async_owner.context);
  if (state->source.context != NULL &&
      state->source.ops != NULL &&
      state->source.ops->destroy != NULL)
    state->source.ops->destroy(state->source.context);
  state->source.ops = NULL;
  state->source.context = NULL;
  mysql_cursor_row_store_destroy(&state->rows);
  free(state);
}

static orm_status_t mysql_cursor_column_count(
    void *context, uint64_t *out_count) {
  const mysql_cursor_state_t *state =
      (const mysql_cursor_state_t *)context;
  if (state == NULL || out_count == NULL)
    return ORM_STATUS_INVALID_ARGUMENT;
  *out_count = (uint64_t)state->rows.column_count;
  return ORM_STATUS_OK;
}

static const orm_row_cursor_ops mysql_cursor_ops = {
    sizeof(orm_row_cursor_ops),
    ORM_ROW_CURSOR_OPS_ABI_VERSION,
    "drivers/mysql",
    mysql_cursor_next,
    mysql_cursor_cancel,
    mysql_cursor_destroy,
    NULL,
    mysql_cursor_column_count};

orm_status_t mysql_cursor_start_async(orm_row_cursor *out,
    mysql_async_source *source, const mysql_cursor_config_t *config,
    const orm_async_config_t *async_config, mysql_cursor_async_owner owner,
    orm_error_t *error) {
  if (out == NULL || out->ops != NULL || out->context != NULL || source == NULL || source->context == NULL ||
      config == NULL || config->struct_size < sizeof(*config) ||
      config->abi_version != MYSQL_CURSOR_CONFIG_ABI_VERSION ||
      async_config == NULL || config->max_columns == 0u ||
      config->max_row_bytes == 0u || config->max_metadata_bytes == 0u ||
      config->max_row_bytes > config->max_result_bytes ||
      config->max_result_rows == 0u || config->max_result_bytes == 0u) {
    mysql_cursor_set_error(error, ORM_STATUS_INVALID_ARGUMENT, "invalid async MySQL cursor");
    return ORM_STATUS_INVALID_ARGUMENT;
  }
  mysql_cursor_state_t *state = NULL;
  orm_status_t allocation = mysql_cursor_allocate(config, &state, error);
  if (allocation != ORM_STATUS_OK) return allocation;
  if (!orm_async_wait_init(&state->wait, async_config)) {
    free(state);
    mysql_cursor_set_error(error, ORM_STATUS_OUT_OF_MEMORY, "allocate async MySQL cursor");
    return ORM_STATUS_OUT_OF_MEMORY;
  }
  state->async = *source;
  state->async_owner = owner;
  source->context = NULL;
  out->ops = &mysql_cursor_ops;
  out->context = state;
  mysql_cursor_set_error(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}

orm_status_t mysql_cursor_start(
    orm_row_cursor *out_cursor,
    mysql_cursor_source_t *source,
    const mysql_column_definition_t *columns,
    size_t column_count,
    const mysql_cursor_config_t *config,
    orm_error_t *error) {
  mysql_cursor_state_t *state;
  mysql_wire_status_t wire_status;

  if (out_cursor == NULL ||
      out_cursor->ops != NULL ||
      out_cursor->context != NULL ||
      !mysql_cursor_source_valid(source) ||
      config == NULL ||
      config->struct_size < sizeof(*config) ||
      config->abi_version != MYSQL_CURSOR_CONFIG_ABI_VERSION ||
      config->max_result_rows == 0u ||
      config->max_result_bytes == 0u ||
      config->max_columns == 0u ||
      config->max_metadata_bytes == 0u ||
      config->max_row_bytes == 0u ||
      config->max_row_bytes > (size_t)config->max_result_bytes ||
      (columns == NULL && column_count != 0u)) {
    mysql_cursor_set_error(
        error, ORM_STATUS_INVALID_ARGUMENT,
        "invalid MySQL cursor configuration");
    return ORM_STATUS_INVALID_ARGUMENT;
  }

  orm_status_t allocation = mysql_cursor_allocate(config, &state, error);
  if (allocation != ORM_STATUS_OK) return allocation;

  wire_status = mysql_cursor_row_store_init(
      &state->rows, columns, column_count,
      config->max_columns,
      config->max_metadata_bytes,
      config->max_row_bytes);
  if (wire_status != MYSQL_WIRE_STATUS_OK) {
    const orm_status_t status = mysql_cursor_wire_status(wire_status);
    mysql_cursor_row_store_destroy(&state->rows);
    free(state);
    mysql_cursor_set_error(
        error, status,
        wire_status == MYSQL_WIRE_STATUS_LIMIT
            ? "MySQL cursor metadata exceeds configured bounds"
            : "invalid MySQL cursor metadata");
    return status;
  }

  state->source = *source;
  source->ops = NULL;
  source->context = NULL;

  out_cursor->ops = &mysql_cursor_ops;
  out_cursor->context = state;
  mysql_cursor_set_error(error, ORM_STATUS_OK, NULL);
  return ORM_STATUS_OK;
}
