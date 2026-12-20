#include <orm_projection.hpp>
#include "orm_cpp_plugin_row.hpp"
#include <cstring>
#include <tinytest.hpp>

using test_plugin::memory_database;
using test_plugin::sqlite_runtime;

namespace {
orm_status_t ORM_C_CALL reject_connection(const orm_config_t *, orm_connection_t **out, orm_error_t *) {
  *out = nullptr;
  return ORM_STATUS_DRIVER_NOT_REGISTERED;
}
orm_status_t ORM_C_CALL report_connection_error(const orm_config_t *, orm_connection_t **out, orm_error_t *error) {
  *out = nullptr;
  error->status = ORM_STATUS_CONNECTION_ERROR;
  const char detail[] = "test connector refused the connection";
  std::memcpy(error->message, detail, sizeof(detail));
  return error->status;
}
orm_status_t ORM_C_CALL missing_connection(const orm_config_t *, orm_connection_t **out, orm_error_t *) {
  *out = nullptr;
  return ORM_STATUS_OK;
}
} // namespace

spec("ORM public retained ownership C++ facade") {
  it("preserves a connector failure code even when the connector supplies no diagnostic") {
    bool caught = false;
    try { orm::connection db(memory_database(), reject_connection); }
    catch (const orm::status_error &e) {
      caught = true;
      check_equal(e.status(), ORM_STATUS_DRIVER_NOT_REGISTERED);
      check_equal(e.what(), "driver not registered");
    }
    check_true(caught);
  }

  it("retains a custom connector diagnostic after the call returns") {
    bool caught = false;
    try { orm::connection db(memory_database(), report_connection_error); }
    catch (const orm::status_error &e) {
      caught = true;
      check_equal(e.status(), ORM_STATUS_CONNECTION_ERROR);
      check_equal(e.what(), "test connector refused the connection");
    }
    check_true(caught);
  }

  it("rejects a successful connector that did not supply a connection") {
    bool caught = false;
    try { orm::connection db(memory_database(), missing_connection); }
    catch (const orm::status_error &e) { caught = e.status() == ORM_STATUS_INTERNAL_ERROR; }
    check_true(caught);
  }

  it("executes temporary query chains with the same row declared in another translation unit") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
    auto create = db.raw("create table person(id integer primary key, score integer)").execute();
    check_equal(create.next(result).kind, CFLOW_STEP_VALUE_AND_DONE);
    auto insert = db.insert("person").set("id", 7).set("score", 19).execute();
    check_equal(insert.next(result).kind, CFLOW_STEP_VALUE_AND_DONE);
    check_equal(result.affected_rows, std::uint64_t{1});
    auto rows = db.select("person").column("score").column("id")
        .where("id", ORM_COMPARE_EQUAL, 7).order_by("id", ORM_ORDER_ASCENDING)
        .limit(1).offset(0).open<plugin_row>(*cmeta_reflected_data(plugin_row));
    plugin_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 7);
    check_equal(row.score, 19L);
  }

  it("requires an explicit module and preserves the runtime across a busy close") {
    orm::runtime empty;
    bool missing = false;
    try { (void)empty.connect(memory_database()); }
    catch (const orm::status_error &e) { missing = e.status() == ORM_STATUS_DRIVER_NOT_REGISTERED; }
    check_true(missing);
    auto initial = sqlite_runtime();
    auto owner = std::move(initial);
    check_null(initial.native_handle());
    {
      auto connection = owner.connect(memory_database());
      bool busy = false;
      try { owner.close(); }
      catch (const orm::status_error &e) { busy = e.status() == ORM_STATUS_BUSY; }
      check_true(busy);
      auto rows = connection.raw("select 19 as score, 7 as id").open<plugin_row>();
      plugin_row row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.id, 7);
      check_equal(row.score, 19L);
    }
    owner.close();
    owner.close();
  }

  it("keeps a reflected publisher alive after the connection and runtime wrappers leave scope") {
    auto rows = [] {
      auto owner = sqlite_runtime();
      auto connection = owner.connect(memory_database());
      return connection.raw("select 11 as id, 21 as score").open<plugin_row>();
    }();
    plugin_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 11);
  }

  it("surfaces checked BUSY and closes after the child handle is released") {
    auto owner = sqlite_runtime();
    auto connection = owner.connect(memory_database());

    {
      auto query = connection.raw("select 1");
      bool busy = false;
      try {
        connection.close();
      } catch (const orm::status_error &error) {
        busy = error.status() == ORM_STATUS_BUSY;
      }
      check_true(busy);
      query.close();
    }

    connection.close();
  }

  it("keeps move-only RAII compatible with retained native ownership") {
    auto owner = sqlite_runtime();
    auto first = owner.connect(memory_database());
    orm::connection moved(std::move(first));
    auto query = moved.raw("select 1");
    query.close();
  }
}
