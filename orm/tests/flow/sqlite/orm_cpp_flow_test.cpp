#include <orm_flow.hpp>
#include <orm.hpp>
#include "orm_cpp_scheduler.hpp"

#include <cmeta/core_data.h>
#include <cmeta/struct.h>
#include <tinytest.hpp>
#include <threads/threads.h>

#include <cstddef>
#include <memory>
#include <utility>

struct reflected_row { int id; long score; };
cmeta_reflect_value(reflected_row, "orm.test.ReflectedRow",
    cmeta_field(int, id)
    cmeta_field(long, score)
);
ORM_BIND_ROW(reflected_row);
template <> inline constexpr auto orm::model<reflected_row> = orm::table("totals",
    orm::key("id", "person_id"), orm::column("score", "points"));

struct readonly_row { int id; long score; };
cmeta_reflect_data(readonly_row, "orm.test.ReadOnlyRow",
    cmeta_field(int, id)
    cmeta_field(long, score)
);
ORM_BIND_ROW(readonly_row);

struct named_row { int id; tstr name; };
cmeta_reflect_value(named_row, "orm.test.NamedRow",
    cmeta_field(int, id)
    cmeta_data_field(tstr, name, CMETA_TSTR_DATA_REF, CMETA_TSTR_TYPE_REF)
);
ORM_BIND_ROW(named_row);

template <class T> using bind_expr = decltype(std::declval<orm::query &>().bind(std::declval<T>()));
template <class T> using set_expr = decltype(std::declval<orm::query &>().set("x", std::declval<T>()));
template <class T> using where_expr = decltype(std::declval<orm::query &>().where(
    "x", ORM_COMPARE_EQUAL, std::declval<T>()));
template <template <class> class Expression, class T, class = void>
constexpr bool accepts = false;
template <template <class> class Expression, class T>
constexpr bool accepts<Expression, T, std::void_t<Expression<T>>> = true;
static_assert(!accepts<bind_expr, const unsigned char (&)[2]>);
static_assert(!accepts<set_expr, void *>);
static_assert(!accepts<where_expr, int *>);
static_assert(accepts<bind_expr, bool> && accepts<where_expr, std::nullptr_t>);
static_assert(accepts<set_expr, const char (&)[4]> && accepts<bind_expr, orm_blob_t>);
static_assert(accepts<bind_expr, vstr> && accepts<set_expr, vstr> && accepts<where_expr, vstr>);
static_assert(accepts<bind_expr, std::string_view> && accepts<set_expr, std::string_view> &&
              accepts<where_expr, std::string_view>);
static_assert(std::is_same_v<decltype(orm::column::name), std::string_view>);
static_assert(std::is_same_v<decltype(orm_condition_t::column), vstr>);
static_assert(std::is_same_v<decltype(turbodb_value_data_t::text_value), vstr>);

// A stored chain owns temporaries. Named builders continue to mutate in place.
template <typename T> constexpr bool config_chain =
    std::is_same_v<decltype(std::declval<T>().option("filename", ":memory:")), T> &&
    std::is_same_v<decltype(std::declval<T>().max_result_rows(1)), T> &&
    std::is_same_v<decltype(std::declval<T>().max_result_bytes(1)), T> &&
    std::is_same_v<decltype(std::declval<T>().max_parameters(1)), T> &&
    std::is_same_v<decltype(std::declval<T>().max_predicates(1)), T> &&
    std::is_same_v<decltype(std::declval<T>().max_parameter_bytes(1)), T>;
static_assert(config_chain<orm::config &> && config_chain<orm::config>);

using typed_adapter = const cflow_function_typed_adapter_projection &;
template <typename T> constexpr bool flow_chain =
    std::is_same_v<decltype(std::declval<T>().filter(std::declval<cflow_filter_callable>())), T> &&
    std::is_same_v<decltype(std::declval<T>().map(std::declval<cflow_map_callable>())), T> &&
    std::is_same_v<decltype(std::declval<T>().filter(std::declval<typed_adapter>())), T> &&
    std::is_same_v<decltype(std::declval<T>().map(std::declval<typed_adapter>())), T> &&
    std::is_same_v<decltype(std::declval<T>().take(1)), T>;
static_assert(flow_chain<orm::flow &> && flow_chain<orm::flow>);

#define ORM_CPP_FLOW_DATA_PREFIX_SIZE                                        \
  (offsetof(cmeta_data_desc, shape) +                                        \
   sizeof(((cmeta_data_desc *)0)->shape))

Struct(orm_cpp_flow_row,
    (int, id),
    (long, score)
);

static const cmeta_type_identity orm_cpp_flow_row_identity =
    CMETA_TYPE_ID_ATOM_INIT("orm.test.CppFlowRow");
static const cmeta_type_traits orm_cpp_flow_row_traits = {
    CMETA_TRAIT_TRIVIAL_COPY | CMETA_TRAIT_TRIVIAL_DESTROY,
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
static const cmeta_type_desc orm_cpp_flow_row_type = {
    "orm_cpp_flow_row", sizeof(orm_cpp_flow_row), alignof(orm_cpp_flow_row),
    CMETA_T_OBJECT, nullptr, &orm_cpp_flow_row_traits,
    &orm_cpp_flow_row_identity};
static const cmeta_data_field_desc orm_cpp_flow_row_fields[] = {
    {"orm.test.CppFlowRow.id", "id", offsetof(orm_cpp_flow_row, id),
     &cmeta_data_int},
    {"orm.test.CppFlowRow.score", "score", offsetof(orm_cpp_flow_row, score),
     &cmeta_data_long}};
static const cmeta_data_struct_shape orm_cpp_flow_row_shape = {
    StructMeta(orm_cpp_flow_row), orm_cpp_flow_row_fields, 2u};
static const cmeta_data_desc orm_cpp_flow_row_data = {
    ORM_CPP_FLOW_DATA_PREFIX_SIZE,
    CMETA_DATA_DESC_ABI_VERSION,
    "orm.test.CppFlowRow.data",
    "CppFlowRow",
    CMETA_DATA_STRUCT,
    &orm_cpp_flow_row_type,
    &orm_cpp_flow_row_shape,
    nullptr, nullptr, nullptr, nullptr,
    nullptr, nullptr, nullptr, nullptr};

static const cmeta_type_desc row_pointer_type = {
    "reflected_row *", sizeof(reflected_row *), alignof(reflected_row *),
    CMETA_T_POINTER, cmeta_reflected_storage(reflected_row), nullptr, nullptr};
CMETA_FUNCTION_METADATA_AS_ABI(row_selected, "row_selected", value, &cmeta_type_bool, CMETA_ABI_SCALAR,
    (reflected_row *, row, CMETA_PARAM_IN, &row_pointer_type, CMETA_ABI_OBJECT_POINTER));
CMETA_FUNCTION_METADATA_AS_ABI(row_increment, "row_increment", fallible, &cmeta_type_int, CMETA_ABI_SCALAR,
    (reflected_row *, row, CMETA_PARAM_IN, &row_pointer_type, CMETA_ABI_OBJECT_POINTER),
    (reflected_row *, result, CMETA_PARAM_OUT, &row_pointer_type, CMETA_ABI_OBJECT_POINTER));
bool row_selected(reflected_row *row) { return row->id > 7; }
int row_increment(reflected_row *row, reflected_row *result) {
  *result = *row;
  ++result->id;
  return 0;
}
static bool select_adapter(const cmeta_callable *, void *out, const void *const *args) {
  *static_cast<bool *>(out) = row_selected(const_cast<reflected_row *>(
      static_cast<const reflected_row *>(args[0])));
  return true;
}
static bool increment_adapter(const cmeta_callable *, void *out, const void *const *args) {
  return row_increment(const_cast<reflected_row *>(
      static_cast<const reflected_row *>(args[0])), static_cast<reflected_row *>(out)) == 0;
}
static cmeta_callable row_adapter(const cmeta_function_desc *function, cmeta_callable_invoke_fn invoke) {
  cmeta_callable adapter{};
  adapter.meta.effects = function->effects;
  adapter.meta.properties = function->properties;
  adapter.dispatch = CMETA_CALLABLE_DISPATCH_ADAPTER;
  adapter.invoke = invoke;
  return adapter;
}

namespace {
template <typename Row> struct typed_flow_observer {
  int count = 0;
  int last_id = 0;
  int completed = 0;
  int failed = 0;
  cflow_subscriber_callbacks callbacks{
      [](void *user, const cmeta_type_desc *, const void *value) {
        auto &self = *static_cast<typed_flow_observer *>(user);
        ++self.count;
        self.last_id = static_cast<const Row *>(value)->id;
        return true;
      },
      [](void *user, const char *) { ++static_cast<typed_flow_observer *>(user)->failed; },
      [](void *user) { ++static_cast<typed_flow_observer *>(user)->completed; }, this};
  cflow_subscriber sink = cflow_subscriber_from_callbacks(&callbacks);
};
using flow_observer = typed_flow_observer<orm_cpp_flow_row>;

template <typename Row>
void await_rows(cflow_scheduler &scheduler, const typed_flow_observer<Row> &observer,
                int expected) {
  test_plugin::pump_until(scheduler, [&] { return observer.count >= expected || observer.failed; });
}

using test_plugin::flow_scheduler;
orm::flow make_flow(orm::connection &connection) {
  return connection.raw("select 7 as id, 19 as score union all select 11, 29")
      .open<orm_cpp_flow_row>(orm_cpp_flow_row_data).pipe();
}
}

spec("ORM thin C++ CFlow facade") {
  it("owns a raw query result with bound text after the connection is gone") {
    const auto result = [] {
      orm::connection db(orm::config("sqlite").option("filename", ":memory:"));
      return db.raw("select ? as id, ? as name").bind(7)
          .bind(std::string_view{"A\0B", 3}).one<named_row>();
    }();
    check_equal(result->id, 7);
    check_true(tstr_eq_v(result->name, VSTR_LIT("A\0B")));
  }

  it("keeps owned configuration chains alive through a later connection") {
    const auto &cfg = orm::config("sqlite").option("filename", ":memory:")
        .max_result_bytes(4096).max_parameters(4).max_predicates(3)
        .max_parameter_bytes(16).max_result_rows(1);
    orm::connection connection(cfg);
    bool limited = false;
    try { (void)connection.select("totals").limit(2); }
    catch (const orm::status_error &error) { limited = error.status() == ORM_STATUS_LIMIT_EXCEEDED; }
    check_true(limited);
    auto rows = connection.raw("select 1 as id, 2 as score").open<reflected_row>();
    reflected_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.score, 2L);
  }

  it("applies grouped member predicates before async pagination and subscription") {
    orm::connection db(orm::config("sqlite").option("filename", ":memory:"));
    orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
    auto create = db.raw("create view totals as select 2 as points, 1 as person_id "
                         "union all select 3, 5 union all select 19, 7").execute();
    check_equal(create.next(result).kind, CFLOW_STEP_VALUE_AND_DONE);
    flow_scheduler scheduler;
    typed_flow_observer<reflected_row> observer;
    orm_async_config_t async{sizeof(async), &scheduler.native, 1u, 10000u};
    const auto id = orm::field(&reflected_row::id);
    const auto score = orm::field(&reflected_row::score);
    auto run = db.select<reflected_row>().where((id == 1) || (score >= 19))
        .where(id > 1).order_by(&reflected_row::id, ORM_ORDER_ASCENDING).limit(1)
        .open_async(async)
        .pipe().take(1u).subscribe(scheduler.native, observer.sink);
    check_equal(run.request(1u).status, CFLOW_STATUS_OK);
    await_rows(scheduler.native, observer, 1);
    check_equal(observer.failed, 0);
    check_equal(observer.count, 1);
    check_equal(observer.last_id, 7);
    check_equal(observer.completed, 1);
  }

  it("checks storage and semantic identity before consuming the query") {
    orm::connection db(orm::config("sqlite").option("filename", ":memory:"));
    auto query = db.raw("select 19 as score, 7 as id");
    const auto rejects = [&](auto attempt) {
      bool rejected = false;
      try { attempt(); }
      catch (const orm::status_error &e) { rejected = e.status() == ORM_STATUS_TYPE_ERROR; }
      check_true(rejected);
      check_not_null(query.native_handle());
    };
    rejects([&] { (void)std::move(query).open<int>(orm_cpp_flow_row_data); });
    struct unaligned { unsigned char bytes[sizeof(orm_cpp_flow_row)]; };
    rejects([&] { (void)std::move(query).open<unaligned>(orm_cpp_flow_row_data); });
    static_assert(sizeof(reflected_row) == sizeof(orm_cpp_flow_row));
    rejects([&] { (void)std::move(query).open<reflected_row>(orm_cpp_flow_row_data); });
    rejects([&] { (void)std::move(query).open<readonly_row>(); });
    auto equivalent = *cmeta_reflected_data(reflected_row);
    auto rows = std::move(query).open<reflected_row>(equivalent);
    reflected_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 7);
    check_equal(row.score, 19L);
  }

  it("uses the same row admission in transactions and async flows") {
    orm::connection db(orm::config("sqlite").option("filename", ":memory:"));
    flow_scheduler scheduler;
    orm_async_config_t async{sizeof(async), &scheduler.native, 1u, 10000u};
    auto query = db.raw("select 7 as id, 19 as score");
    bool rejected = false;
    try { (void)std::move(query).open_async<reflected_row>(orm_cpp_flow_row_data, async); }
    catch (const orm::status_error &e) { rejected = e.status() == ORM_STATUS_TYPE_ERROR; }
    check_true(rejected);
    auto tx = db.begin();
    rejected = false;
    try { (void)std::move(query).open<reflected_row>(tx, orm_cpp_flow_row_data); }
    catch (const orm::status_error &e) { rejected = e.status() == ORM_STATUS_TYPE_ERROR; }
    check_true(rejected);
    {
      auto rows = std::move(query).open<reflected_row>(tx);
      reflected_row row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.score, 19L);
    }
    tx.commit();
    typed_flow_observer<reflected_row> observer;
    auto run = db.raw("select 7 as id, 19 as score").open_async<reflected_row>(async)
        .pipe().take(1u).subscribe(scheduler.native, observer.sink);
    check_equal(run.request(1u).status, CFLOW_STATUS_OK);
    await_rows(scheduler.native, observer, 1);
    check_equal(observer.failed, 0);
    check_equal(observer.count, 1);
    check_equal(observer.last_id, 7);
    check_equal(observer.completed, 1);
    run.close();
  }

  it("preserves SQL NULL, empty text and empty BLOB as distinct SQLite storage classes") {
    orm::connection db(orm::config("sqlite").option("filename", ":memory:"));
    auto query = db.raw("select (?1 is null and ?2 is null) as id, "
                        "(typeof(?3)='text' and length(?3)=0 and "
                        "typeof(?4)='blob' and length(?4)=0 and ?5=?3 and ?6=?3) as score");
    query.bind(nullptr).bind(orm_null()).bind(vstr{})
        .bind(orm_blob_t{nullptr, 0}).bind("").bind(orm_text_v({nullptr, 0}));
    auto rows = std::move(query).open<reflected_row>();
    reflected_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 1);
    check_equal(row.score, 1L);
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("copies explicit tstr and vstr lengths before the input buffers expire") {
    char settings[] = "sqlite:memory:!";
    auto config = orm::config(std::string_view{settings, 6}).option("filename", vstr{settings + 6, 8});
    settings[0] = settings[6] = '!';
    orm::connection db(config);
    constexpr std::string_view sql = "select (hex(?1)='410042') as id, "
                                     "(hex(?2)='430044' and ?3=?1 and ?4=?2 and ?5=?2) as score";
    auto query = db.raw(sql);
    {
      std::unique_ptr<char, decltype(&tstr_free)> text(tstr_from_v(VSTR_LIT("A\0B")), &tstr_free);
      check_not_null(text.get());
      char bytes[] = {'C', 0, 'D'};
      const vstr tag = vstr_from_buf(bytes, sizeof(bytes));
      query.bind(tstr_to_v(text.get())).bind(tag)
          .bind(orm_text_tstr(text.get())).bind(turbodb_text_v(tag))
          .bind(std::string_view{bytes, sizeof(bytes)});
      text.get()[2] = 'z';
      bytes[2] = 'z';
    }
    auto rows = std::move(query).open<reflected_row>();
    reflected_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 1);
    check_equal(row.score, 1L);
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("preserves explicit binary lengths and boolean bindings") {
    orm::connection db(orm::config("sqlite").option("filename", ":memory:"));
    const unsigned char bytes[] = {0, 42, 83};
    auto query = db.raw("select length(?1) as id, ?2 as score where ?3 = ?1");
    query.bind(orm_blob_t{bytes, sizeof(bytes)}).bind(true).bind(orm_blob(bytes, sizeof(bytes)));
    auto rows = std::move(query).open<reflected_row>();
    reflected_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 3);
    check_equal(row.score, 1L);
  }

  it("uses CMeta lifecycle for subscribed rows containing owned text") {
    orm::connection db(orm::config("sqlite").option("filename", ":memory:"));
    flow_scheduler scheduler;
    named_row retained{};
    cflow_subscriber_callbacks callbacks{
        [](void *user, const cmeta_type_desc *type, const void *value) {
          return type->traits->copy_construct(user, value);
        },
        [](void *, const char *) {},
        [](void *) {}, &retained};
    auto sink = cflow_subscriber_from_callbacks(&callbacks);
    auto rows = db.raw("select 'Alice' as name, 7 as id union all select 'Bob', 8")
        .open<named_row>();
    const auto *type = cflow_publisher_output_type(rows.native_handle());
    check_equal(cmeta_type_require_traits(type, CMETA_TRAIT_COPY | CMETA_TRAIT_MOVE |
                                                CMETA_TRAIT_DESTROY), CMETA_OK);
    check_null(cmeta_reflected_storage(named_row)->traits);
    auto run = std::move(rows).pipe().take(1u).subscribe(scheduler.native, sink);
    check_equal(run.request(1u).status, CFLOW_STATUS_OK);
    scheduler.drain();
    check_true(run.done());
    run.close();
    check_equal(retained.id, 7);
    check_equal(retained.name, "Alice");
    named_row moved{};
    type->traits->move_construct(&moved, &retained);
    check_null(retained.name);
    check_equal(moved.name, "Alice");
    type->traits->destroy(&moved);
    check_null(moved.name);
  }

  it("runs reflected row filter and map with demand preserved across rejected rows") {
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    auto rows = connection.raw("select 7 as id, 19 as score union all select 11, 29")
        .open<reflected_row>();
    const auto *type = cflow_publisher_output_type(rows.native_handle());
    cflow_function_typed_adapter_projection filter{}, map{};
    check_equal(cflow_function_typed_filter_projection_admit(&row_selected__function_meta,
        &row_selected__function_abi_meta, row_adapter(&row_selected__function_meta, select_adapter),
        type, &filter), CFLOW_FUNCTION_PROJECTION_OK);
    check_equal(cflow_function_typed_adapter_projection_admit(&row_increment__function_meta,
        &row_increment__function_abi_meta, row_adapter(&row_increment__function_meta, increment_adapter),
        type, type, &map), CFLOW_FUNCTION_PROJECTION_OK);
    flow_scheduler scheduler;
    typed_flow_observer<reflected_row> observer;
    auto pipeline = std::move(rows).pipe().filter(filter).map(map).take(1u);
    auto moved = std::move(pipeline);
    bool rejected = false;
    try { pipeline.take(1u); } catch (const orm::flow_error &) { rejected = true; }
    check_true(rejected);
    auto run = moved.subscribe(scheduler.native, observer.sink);
    check_equal(run.request(1u).status, CFLOW_STATUS_OK);
    scheduler.drain();
    check_equal(observer.count, 1);
    check_equal(observer.last_id, 12);
    check_equal(observer.completed, 1);
    check_equal(observer.failed, 0);
  }

  it("keeps a pipeline usable after subscription admission fails") {
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    flow_scheduler scheduler;
    flow_observer observer;
    cflow_scheduler invalid{};
    auto pipeline = make_flow(connection);
    bool rejected = false;
    try { (void)pipeline.subscribe(invalid, observer.sink); }
    catch (const orm::flow_error &) { rejected = true; }
    check_true(rejected);
    auto run = pipeline.take(1u).subscribe(scheduler.native, observer.sink);
    check_equal(run.request(1u).status, CFLOW_STATUS_OK);
    scheduler.drain();
    check_equal(observer.count, 1);
  }

  it("rejects invalid async configuration without consuming the query") {
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    flow_scheduler scheduler;
    orm_async_config_t async{sizeof(orm_async_config_t), &scheduler.native, 1u, 0u};
    auto query = connection.raw("select 7 as id, 19 as score");
    bool rejected = false;
    try { (void)std::move(query).open_async<orm_cpp_flow_row>(orm_cpp_flow_row_data, async); }
    catch (const orm::status_error &) { rejected = true; }
    check_true(rejected);
    auto rows = std::move(query).open<orm_cpp_flow_row>(orm_cpp_flow_row_data);
    orm_cpp_flow_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 7);
  }

  it("runs SQLite async through the C++ pipeline with bounded demand") {
    enum { timeout_ticks = 10000 };
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    flow_scheduler scheduler;
    flow_observer observer;
    orm_async_config_t async{sizeof(async), &scheduler.native, 1u, timeout_ticks};
    auto run = connection.raw("select 7 as id, 19 as score union all select 11, 29")
        .open_async<orm_cpp_flow_row>(orm_cpp_flow_row_data, async).pipe().take(2u)
        .subscribe(scheduler.native, observer.sink);
    (void)cflow_scheduler_run_ready(&scheduler.native);
    check_equal(observer.count, 0);
    for (int expected = 1; expected <= 2; ++expected) {
      check_equal(run.request(1u).status, CFLOW_STATUS_OK);
      await_rows(scheduler.native, observer, expected);
      check_equal(observer.count, expected);
      check_equal(observer.last_id, expected == 1 ? 7 : 11);
      (void)cflow_scheduler_advance(&scheduler.native, 1u);
      check_equal(observer.count, expected);
    }
    check_equal(observer.failed, 0);
    check_equal(observer.completed, 1);
    run.close();
    auto rows = connection.raw("select 23 as id, 31 as score")
        .open<orm_cpp_flow_row>(orm_cpp_flow_row_data);
    orm_cpp_flow_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 23);
  }

  it("keeps temporary publisher and graph alive until subscription close") {
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    flow_scheduler scheduler;
    flow_observer observer;
    auto run = make_flow(connection).take(1u).subscribe(scheduler.native, observer.sink);
    scheduler.drain();
    check_equal(observer.count, 0);
    check_equal(run.request(1u).status, CFLOW_STATUS_OK);
    scheduler.drain();
    check_equal(observer.count, 1);
    check_equal(observer.last_id, 7);
    check_equal(observer.completed, 1);
    check_equal(observer.failed, 0);
    check_true(run.done());
    run.close();
    run.close();
    check_equal(run.request(1u).status, CFLOW_STATUS_INVALID_ARGUMENT);
  }

  it("preserves graph addresses when moving an active subscription") {
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    flow_scheduler scheduler;
    flow_observer observer;
    auto first = make_flow(connection).subscribe(scheduler.native, observer.sink);
    auto moved = std::move(first);
    check_equal(moved.request(1u).status, CFLOW_STATUS_OK);
    scheduler.drain();
    check_equal(observer.count, 1);
    check_equal(observer.completed, 0);
    check_equal(moved.request(2u).status, CFLOW_STATUS_OK);
    scheduler.drain();
    check_equal(observer.count, 2);
    check_equal(observer.last_id, 11);
    check_equal(observer.completed, 1);
  }

  it("cancels pending demand before scheduler delivery") {
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    flow_scheduler scheduler;
    flow_observer observer;
    auto run = make_flow(connection).subscribe(scheduler.native, observer.sink);
    check_equal(run.request(1u).status, CFLOW_STATUS_OK);
    run.cancel();
    scheduler.drain();
    check_equal(observer.count, 0);
    check_equal(run.status(), CFLOW_STATUS_CANCELLED);
  }

  it("rejects resubscribing a consumed pipeline") {
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    flow_scheduler scheduler;
    flow_observer observer;
    auto pipeline = make_flow(connection);
    auto run = pipeline.subscribe(scheduler.native, observer.sink);
    bool rejected = false;
    try { (void)pipeline.subscribe(scheduler.native, observer.sink); }
    catch (const orm::flow_error &) { rejected = true; }
    check_true(rejected);
  }

  it("only owns C handles and forwards typed Publisher demand") {
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    orm::publisher<orm_cpp_flow_row> rows = std::move(connection.raw(
        "select 7 as id, 19 as score union all select 11, 29 order by id"))
                    .open<orm_cpp_flow_row>(orm_cpp_flow_row_data);
    cflow_publish_context context{};
    orm_cpp_flow_row first{};
    orm_cpp_flow_row second{};
    check_equal(rows.next(first, context).kind, CFLOW_STEP_VALUE);
    check_equal(first.id, 7);
    check_equal(first.score, 19L);
    check_equal(rows.next(second).kind, CFLOW_STEP_VALUE);
    check_equal(second.id, 11);
    check_equal(second.score, 29L);
    check_equal(rows.next(second).kind, CFLOW_STEP_DONE);
  }

  it("forwards command demand and affected rows through the C Publisher") {
    orm::connection connection(orm::config("sqlite").option("filename", ":memory:"));
    orm::publisher<orm_command_result_t> create = std::move(connection.raw(
        "create table cpp_flow_command(id integer, score integer)"))
                      .execute();
    orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
    check_equal(create.next(result).kind, CFLOW_STEP_VALUE_AND_DONE);
    check_equal(result.affected_rows, uint64_t{0});

    auto insert = std::move(connection.raw(
        "insert into cpp_flow_command values(7, 19)"))
                      .execute();
    result = ORM_COMMAND_RESULT_INIT;
    check_equal(insert.next(result).kind, CFLOW_STEP_VALUE_AND_DONE);
    check_equal(result.affected_rows, uint64_t{1});

    orm::publisher<orm_cpp_flow_row> rows = std::move(connection.raw(
        "select id, score from cpp_flow_command"))
                    .open<orm_cpp_flow_row>(orm_cpp_flow_row_data);
    orm_cpp_flow_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 7);
    check_equal(row.score, 19L);
  }
}
