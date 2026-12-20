#define TINYTEST_NO_MAIN
#include <orm_unit_of_work.hpp>
#include <orm_session.hpp>
#include "orm_cpp_plugin_row.hpp"
#include <cmeta/core_data.h>
#include <tinytest.hpp>
#include <limits>

ORM_BIND_ROW(plugin_row);

using stamp = unsigned char[3];
CMETA_DEFINE_FIXED_BYTES(stamp, stamp, 3u, "orm.test.Stamp", "Stamp");

struct profile {
  int id;
  tstr name;
  stamp mark;
  int created;
  int revision;
};
cmeta_reflect_value(profile, "orm.test.Profile",
    cmeta_field(int, id)
    cmeta_data_field(tstr, name, CMETA_TSTR_DATA_REF, CMETA_TSTR_TYPE_REF)
    cmeta_data_field(stamp, mark, &stamp_cmeta_data, &stamp_cmeta_type)
    cmeta_field(int, created)
    cmeta_field(int, revision)
);
ORM_BIND_ROW(profile);
template <> inline constexpr auto orm::model<profile> = orm::table(std::string_view{"profiles!", 8},
    orm::generated_key(std::string_view{"id"}, vstr{"profile_id!", 10}),
    orm::column(vstr{"name!", 4}, std::string_view{"display_name!", 12}),
    orm::insert_only(std::string_view{"created"}), orm::read_only("revision"));
static_assert(orm::model<profile>.name == "profiles");
static_assert(orm::model<profile>.columns[1].member == "name");
static_assert(orm::model<profile>.columns[1].name == "display_name");

struct account { int tenant; int id; double balance; };
cmeta_reflect_value(account, "orm.test.Account",
    cmeta_field(int, tenant)
    cmeta_field(int, id)
    cmeta_field(double, balance)
);
ORM_BIND_ROW(account);
template <> inline constexpr auto orm::model<account> = orm::table("accounts",
    orm::key("id", "account_id"), orm::key("tenant", "org"));

struct label_row { tstr label; int score; };
cmeta_reflect_value(label_row, "orm.test.LabelRow",
    cmeta_data_field(tstr, label, CMETA_TSTR_DATA_REF, CMETA_TSTR_TYPE_REF)
    cmeta_field(int, score)
);
ORM_BIND_ROW(label_row);
template <> inline constexpr auto orm::model<label_row> = orm::table("labels",
    orm::key(std::string_view{"label!", 5}));
static_assert(orm::model<label_row>.columns[0].name == "label");

struct ledger { int entry; };
cmeta_reflect_value(ledger, "orm.test.Ledger", cmeta_field(int, entry));
ORM_BIND_ROW(ledger);
template <> inline constexpr auto orm::model<ledger> = orm::table("ledger");

struct flag_row { int id; bool enabled; };
cmeta_reflect_value(flag_row, "orm.test.Flag",
    cmeta_field(int, id)
    cmeta_data_field(bool, enabled, &cmeta_data_bool, &cmeta_type_bool)
);
ORM_BIND_ROW(flag_row);
template <> inline constexpr auto orm::model<flag_row> = orm::table("flags",
    orm::key("id"), orm::column("enabled", "is_enabled"));

struct person_key { int id; };
cmeta_reflect_value(person_key, "orm.test.PersonKey", cmeta_field(int, id));
ORM_BIND_ROW(person_key);
template <> inline constexpr auto orm::model<person_key> = orm::table("people",
    orm::key("id", "person_id"));

struct audit { int id; };
cmeta_reflect_value(audit, "orm.test.Audit", cmeta_field(int, id));
ORM_BIND_ROW(audit);
template <> inline constexpr auto orm::model<audit> = orm::table("audit", orm::generated_key("id"));

struct ambiguous { int id; int score; };
cmeta_reflect_value(ambiguous, "orm.test.Ambiguous",
    cmeta_field(int, id)
    cmeta_field(int, score)
);
ORM_BIND_ROW(ambiguous);
template <> inline constexpr auto orm::model<ambiguous> = orm::table("ambiguous",
    orm::key("id", "SCORE"));

using test_plugin::memory_database;
using test_plugin::sqlite_runtime;

namespace {
struct undeclared_row { int id; };
static_assert(!orm::detail::has_row_data<undeclared_row> && !orm::detail::has_model<undeclared_row>);
static_assert(orm::detail::has_row_data<plugin_row> && orm::detail::has_model<plugin_row>);
static_assert(!orm::detail::has_sqlite_schema<plugin_row>);

template <typename T> using score_equal = decltype(orm::field(&plugin_row::score) == std::declval<T>());
template <typename T> using flag_equal = decltype(orm::field(&flag_row::enabled) == std::declval<T>());
template <typename T> using score_like = decltype(orm::field(&plugin_row::score).like(std::declval<T>()));
template <typename T> using score_in = decltype(orm::field(&plugin_row::score).in(std::declval<T>()));
template <typename T> using flag_in = decltype(orm::field(&flag_row::enabled).not_in(std::declval<T>()));
template <typename T> using score_between = decltype(orm::field(&plugin_row::score).between(1, std::declval<T>()));
template <typename T> using ordered_field = decltype(orm::field(std::declval<T>()).not_between(1, 2));
template <typename T> using minimum = decltype(orm::min(std::declval<T>()));
template <typename T> using maximum = decltype(orm::max(std::declval<T>()));
template <typename T> using unique_count = decltype(orm::count_distinct(std::declval<T>()));
template <typename T> using score_patch = decltype(std::declval<orm::patch_command<plugin_row> &>()
    .set(&plugin_row::score, std::declval<T>()));
template <typename T> using row_patch = decltype(std::declval<orm::patch_command<plugin_row> &>()
    .set(std::declval<T>(), 1));
template <typename T> using row_filter = decltype(std::declval<orm::selection<plugin_row> &>()
    .where(std::declval<T>()));
template <template <typename> class Expr, typename T, typename = void>
constexpr bool valid = false;
template <template <typename> class Expr, typename T>
constexpr bool valid<Expr, T, std::void_t<Expr<T>>> = true;
static_assert(valid<score_equal, int> && !valid<score_equal, bool>);
static_assert(valid<flag_equal, bool> && !valid<flag_equal, int>);
static_assert(valid<score_in, std::array<int, 2>> && valid<score_in, std::vector<long>>);
static_assert(!valid<score_in, std::vector<bool>> && !valid<score_in, std::vector<double>>);
static_assert(!valid<score_in, std::string> && !valid<score_in, const char (&)[3]>);
static_assert(!valid<score_in, int *> && !valid<score_in, std::vector<std::nullptr_t>>);
static_assert(valid<flag_in, std::vector<bool>> && !valid<flag_in, std::vector<int>>);
static_assert(valid<score_between, long> && !valid<score_between, double> && !valid<score_between, bool>);
static_assert(valid<ordered_field, decltype(&plugin_row::id)>);
static_assert(!valid<ordered_field, decltype(&flag_row::enabled)>);
static_assert(!valid<ordered_field, decltype(&profile::mark)>);
static_assert(!valid<minimum, decltype(&flag_row::enabled)> && !valid<maximum, decltype(&flag_row::enabled)>);
static_assert(!valid<minimum, decltype(&label_row::label)> && !valid<maximum, decltype(&profile::mark)>);
static_assert(valid<unique_count, decltype(&flag_row::enabled)> && valid<unique_count, decltype(&label_row::label)>);
static_assert(!valid<score_equal, const char *> && !valid<score_like, std::string>);
static_assert(valid<score_patch, long> && !valid<score_patch, double>);
static_assert(!valid<score_equal, vstr> && !valid<score_patch, vstr>);
static_assert(!valid<row_patch, int account::*>);
template <typename T> using adjust_score = decltype(std::declval<orm::patch_command<plugin_row>>()
    .decrement(&plugin_row::score, std::declval<T>()));
template <typename T> using guard_score = decltype(std::declval<orm::patch_command<plugin_row> &>()
    .where(&plugin_row::score, orm::compare::ge, std::declval<T>()));
template <typename T> using adjust_column = decltype(std::declval<orm::query>()
    .increment("points", std::declval<T>()));
template <typename T> using adjust_flag = decltype(std::declval<orm::patch_command<flag_row>>()
    .increment(std::declval<T>()));
static_assert(valid<adjust_score, unsigned> && !valid<adjust_score, bool> && !valid<adjust_score, double>);
static_assert(valid<guard_score, int> && !valid<guard_score, double> && !valid<guard_score, std::nullptr_t>);
static_assert(valid<adjust_column, double> && !valid<adjust_column, bool> && !valid<adjust_column, vstr>);
static_assert(!valid<adjust_flag, decltype(&flag_row::enabled)> && !valid<adjust_flag, int account::*>);
template <typename T> using compare_score = decltype(std::declval<orm::patch_command<plugin_row> &>()
    .expect(&plugin_row::score, std::declval<T>()));
template <typename T> using compare_field = decltype(std::declval<orm::patch_command<plugin_row> &>()
    .expect(std::declval<T>(), 1));
template <typename T> using apply_write = decltype(std::declval<T>().affected());
template <typename Row> using query_first = decltype(std::declval<orm::query>().first<Row>());
template <typename Row> using query_one = decltype(std::declval<orm::query>().one<Row>());
template <typename Row> using query_exists = decltype(std::declval<orm::query>().exists<Row>());
template <typename Q> using query_read = decltype(std::declval<Q>().template one<plugin_row>());
static_assert(std::is_same_v<query_first<profile>, orm::row_result<profile>>);
static_assert(std::is_same_v<query_one<profile>, orm::row_result<profile>>);
static_assert(std::is_same_v<query_exists<profile>, bool>);
static_assert(std::is_same_v<apply_write<orm::query>, std::uint64_t>);
static_assert(std::is_same_v<decltype(std::declval<orm::query &>().all_rows()), orm::query &>);
static_assert(std::is_same_v<decltype(std::declval<orm::query>().all_rows()), orm::query>);
static_assert(!valid<query_read, orm::query &> && !valid<apply_write, orm::query &>);
static_assert(!valid<query_first, undeclared_row> && !valid<query_one, undeclared_row> &&
              !valid<query_exists, undeclared_row>);
template <typename T> using stage_batch = decltype(std::declval<orm::unit_of_work &>()
    .insert_many(std::declval<const T &>()));
static_assert(valid<compare_score, long> && !valid<compare_score, bool> && !valid<compare_score, double>);
static_assert(!valid<compare_field, int account::*>);
static_assert(std::is_same_v<apply_write<orm::model_command>, std::uint64_t>);
static_assert(!valid<apply_write, orm::model_command &> && !valid<apply_write, orm::patch_command<profile> &>);
static_assert(valid<stage_batch, profile[2]> && valid<stage_batch, std::vector<plugin_row>>);
static_assert(!valid<stage_batch, int[2]> && !valid<stage_batch, std::vector<plugin_row *>>);
static_assert(!valid<row_filter, decltype(orm::field(&account::id) == 7)>);
template <typename T> using short_score = decltype(std::declval<orm::selection<plugin_row> &>()
    .where(&plugin_row::score, std::declval<T>()));
template <typename T> using short_id = decltype(std::declval<orm::selection<plugin_row>>()
    .where(std::declval<T>(), 1));
template <typename T> using named_comparison = decltype(std::declval<orm::query>()
    .where("score", std::declval<T>(), 7));
template <typename T> using named_order = decltype(std::declval<orm::query &>()
    .order_by("score", std::declval<T>()));
template <typename T> using next_order = decltype(std::declval<orm::selection<plugin_row>>()
    .distinct().order_by(&plugin_row::score).then_by(std::declval<T>()));
static_assert(std::is_same_v<next_order<int plugin_row::*>, orm::selection<plugin_row>>);
static_assert(valid<next_order, vstr> && valid<next_order, std::string_view>);
static_assert(!valid<next_order, int account::*> && !valid<next_order, int *>);
static_assert(std::is_same_v<decltype(std::declval<orm::query &>().distinct().then_by("id")), orm::query &>);
static_assert(std::is_same_v<short_score<int>, orm::selection<plugin_row> &>);
static_assert(std::is_same_v<short_id<int plugin_row::*>, orm::selection<plugin_row>>);
static_assert(!valid<short_score, bool> && !valid<short_score, const char *>);
static_assert(!valid<short_id, int account::*> && !valid<short_id, int *>);
static_assert(valid<named_comparison, orm::compare> && !valid<named_comparison, orm::order>);
static_assert(valid<named_order, orm::order> && !valid<named_order, orm::compare>);
static_assert(valid<named_order, orm_order_t> && valid<named_comparison, orm_compare_t>);
template <typename Q> using first_row = decltype(std::declval<Q>().first());
template <typename Handle> using borrow_row = decltype(*std::declval<Handle>());
using profile_result = first_row<orm::selection<profile>>;
static_assert(std::is_same_v<profile_result, orm::row_result<profile>>);
static_assert(!valid<first_row, orm::selection<profile> &>);
static_assert(!std::is_copy_constructible_v<profile_result>);
static_assert(std::is_nothrow_move_constructible_v<profile_result>);
static_assert(std::is_same_v<borrow_row<profile_result &>, const profile &>);
static_assert(!valid<borrow_row, profile_result>);

template <typename Action>
orm_status_t status_of(Action action) {
  try { action(); }
  catch (const orm::status_error &error) { return error.status(); }
  return ORM_STATUS_OK;
}

std::uint64_t affected(orm::publisher<orm_command_result_t> command) {
  orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
  const auto step = command.next(result);
  if (step.kind == CFLOW_STEP_ERROR) throw orm::flow_error(step.error);
  if (step.kind != CFLOW_STEP_VALUE_AND_DONE) throw orm::flow_error("missing command result");
  return result.affected_rows;
}
} // namespace

spec("ORM C++ filters and ordering") {
  it("combines saved membership lists and inclusive intervals with keys and other filters") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table people(person_id integer primary key, points integer)").affected();
    (void)db.raw("insert into people values(1,10),(2,20),(3,30),(4,40),(5,50)").affected();
    const auto id = orm::field(&plugin_row::id);
    const auto score = orm::field(&plugin_row::score);
    std::vector<int> ids{1, 2, 2, 3};
    const auto allowed = id.in(ids);
    ids.assign({4, 5});
    const int excluded[] = {1, 3};
    const auto chosen = db.select<plugin_row>().where(allowed && id.not_in(excluded)).one();
    check_equal(chosen->id, 2);
    check_equal(db.from<plugin_row>().where(allowed).count(), INT64_C(3));
    check_false(db.select<plugin_row>().where(allowed).where_key(4).exists());
    check_equal(db.from<plugin_row>().where(score.between(20, 40L)).count(), INT64_C(3));
    check_equal(db.from<plugin_row>().where(score.not_between(20, 40)).count(), INT64_C(2));
    check_equal(db.from<plugin_row>().where(score.between(30, 30)).count(), INT64_C(1));
    check_equal(db.from<plugin_row>().where(score.between(40, 20)).count(), INT64_C(0));
    check_equal(db.from<plugin_row>().where(score.not_between(40, 20)).count(), INT64_C(5));
    const auto outside = db.select<plugin_row>().where(score.not_between(20, 40))
        .where(id.in({5})).one();
    check_equal(outside->id, 5);
    const auto both = (score.between(30, 40) || allowed) && id.not_in({2, 3});
    check_equal(db.from<plugin_row>().where(both).count(), INT64_C(2));
    const auto last = db.select<plugin_row>().where(allowed || (id == 5)).where(id > 3).one();
    check_equal(last->id, 5);
  }

  it("keeps text and byte operands alive and excludes NULL from negated predicates") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table labels(label text, score integer)").affected();
    (void)db.raw("insert into labels values(null,0),('',1),('bee',2),('z',3)").affected();
    (void)db.insert("labels").set("label", VSTR_LIT("a\0b")).set("score", 4).affected();
    const auto label = orm::field(&label_row::label);
    char data[] = {'a', 0, 'b'};
    const auto keep = label.in(std::array<std::string_view, 2>{{{data, sizeof(data)}, ""}});
    data[2] = 'x';
    const auto found = db.select<label_row>().where(keep).where(&label_row::score, 4).one();
    check_equal(tstr_len(found->label), std::size_t{3});
    check_equal(db.from<label_row>().where(keep).count(), INT64_C(2));
    check_equal(db.from<label_row>().where(label.in({VSTR_LIT("a\0b"), VSTR_LIT("z")})).count(), INT64_C(2));
    check_equal(db.from<label_row>().where(label.not_in({"bee", "z"})).count(), INT64_C(2));
    check_equal(db.from<label_row>().where(label.not_in({"bee", "z"}) || label.is_null()).count(), INT64_C(3));
    check_equal(db.from<label_row>().where(label.between(std::string("bee"), VSTR_LIT("z"))).count(), INT64_C(2));
    check_equal(db.from<label_row>().where(label.not_between("bee", "z")).count(), INT64_C(2));
    (void)db.raw("create table profiles(mark blob)").affected();
    (void)db.raw("insert into profiles values(x'010002'),(x'030405')").affected();
    unsigned char bytes[] = {1, 0, 2};
    const auto mark = orm::field(&profile::mark);
    const auto match = mark.in({orm_blob_t{bytes, sizeof(bytes)}});
    bytes[2] = 9;
    check_equal(db.from<profile>().where(match).count(), INT64_C(1));
    check_equal(status_of([&] { (void)mark.not_in({orm_blob_t{bytes, 2}}); }), ORM_STATUS_INVALID_ARGUMENT);
  }

  it("rejects invalid members and restores the statement after a range exceeds a budget") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_predicates(3).max_parameter_bytes(3));
    (void)db.raw("create table labels(label text, score integer)").affected();
    (void)db.raw("insert into labels values('a',1),('bc',2),('d',3)").affected();
    const auto label = orm::field(&label_row::label);
    const auto score = orm::field(&label_row::score);
    auto query = db.select<label_row>().where(score > 1);
    check_equal(status_of([&] { query.where(score.in({})); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { query.where(label.not_in(std::vector<std::string>{})); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { query.where(score.in({UINT64_C(2), UINT64_MAX})); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { query.where(score.not_between(1, UINT64_MAX)); }), ORM_STATUS_OUT_OF_RANGE);
    const char *absent = nullptr;
    check_equal(status_of([&] { query.where(label.in({"a", absent})); }), ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { query.where(label.in({"a", "bc", "d"})); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(status_of([&] { query.where(label.not_in({"d", "abc"})); }), ORM_STATUS_LIMIT_EXCEEDED);
    const auto saved = std::move(query).where(label.in({"a", "bc"})).one();
    check_equal(saved->score, 2);
    auto small = owner.connect(memory_database().max_parameters(1));
    (void)small.raw("create table labels(label text, score integer)").affected();
    check_equal(status_of([&] { (void)small.select<label_row>().where(score.in({1, 2})).exists(); }),
                ORM_STATUS_LIMIT_EXCEEDED);
  }

  it("checks the reported set size before allocation and honors the configured predicate limit") {
    struct sized_input {
      int values[2] = {1, 2};
      std::int64_t reported = 2;
      const int *begin() const { return values; }
      const int *end() const { return values + 2; }
      std::int64_t size() const { return reported; }
    } input;
    const auto id = orm::field(&plugin_row::id);
    input.reported = INT64_C(1) + UINT32_MAX;
    check_equal(status_of([&] { (void)id.in(input); }), ORM_STATUS_LIMIT_EXCEEDED);
    for (int n : {-1, 1, 3}) {
      input.reported = n;
      check_equal(status_of([&] { (void)id.not_in(input); }), ORM_STATUS_INVALID_ARGUMENT);
    }
    auto owner = sqlite_runtime();
    constexpr auto limit = ORM_C_DEFAULT_MAX_PREDICATES + 1u;
    auto db = owner.connect(memory_database().max_predicates(limit).max_parameters(limit));
    (void)db.raw("create table people(person_id integer primary key, points integer)").affected();
    (void)db.raw("insert into people values(1,10),(2,20)").affected();
    std::vector<int> values(limit, 0);
    values.back() = 2;
    const auto allowed = id.in(values);
    auto query = db.select<plugin_row>();
    check_equal(status_of([&] { query.where(allowed || (id == 1)); }), ORM_STATUS_LIMIT_EXCEEDED);
    const auto found = std::move(query).where(allowed).one();
    check_equal(found->id, 2);
  }

  it("resolves member and name shorthand to renamed columns with checked operands") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table people(person_id integer primary key, points integer)").affected();
    (void)db.raw("insert into people values(1,7),(2,7),(3,9)").affected();
    const auto low = db.select<plugin_row>().where(&plugin_row::score, 7)
        .order_by(&plugin_row::id).first();
    check_equal(low->id, 1);
    auto same_score = db.select<plugin_row>();
    same_score.where(std::string_view{"score!", 5}, 7).order_by("id", orm::order::desc);
    check_equal(status_of([&] { same_score.where("id", static_cast<orm::compare>(-1), 1); }),
                ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { same_score.order_by("id", static_cast<orm::order>(-1)); }),
                ORM_STATUS_INVALID_STATE);
    const auto high = std::move(same_score).first();
    check_equal(high->id, 2);
    const auto replaced = db.select<plugin_row>().order_by(&plugin_row::score, orm::order::desc)
        .order_by("id").first();
    check_equal(replaced->id, 1);
    const auto ascending = db.select<plugin_row>().order_by("id", orm::order::asc).first();
    check_equal(ascending->id, low->id);

    auto chosen = db.select<plugin_row>();
    check_equal(status_of([&] { chosen.where(&plugin_row::id, UINT64_MAX); }), ORM_STATUS_OUT_OF_RANGE);
    int plugin_row::*missing = nullptr;
    check_equal(status_of([&] { chosen.where(missing, 1); }), ORM_STATUS_INVALID_ARGUMENT);
    chosen.where(&plugin_row::id, 3);
    const auto saved = std::move(chosen).one();
    check_equal(saved->score, 9L);

    const auto key = orm::field(&plugin_row::id);
    for (int id : {1, 2, 3}) {
      const auto matches = [&](orm::compare op) {
        return db.select<plugin_row>().where("id", op, 2).where(&plugin_row::id, id).exists();
      };
      const auto member_matches = [&](const auto &predicate) {
        return db.from<plugin_row>().where(predicate).where(&plugin_row::id, id).count() == 1;
      };
      check_equal(matches(orm::compare::eq), id == 2);
      check_equal(matches(orm::compare::ne), id != 2);
      check_equal(matches(orm::compare::lt), id < 2);
      check_equal(matches(orm::compare::le), id <= 2);
      check_equal(matches(orm::compare::gt), id > 2);
      check_equal(matches(orm::compare::ge), id >= 2);
      check_equal(member_matches(key == 2), id == 2);
      check_equal(member_matches(key != 2), id != 2);
      check_equal(member_matches(key < 2), id < 2);
      check_equal(member_matches(key <= 2), id <= 2);
      check_equal(member_matches(key > 2), id > 2);
      check_equal(member_matches(key >= 2), id >= 2);
    }
  }

  it("rejects ordered and pattern comparisons with SQL NULL in named and grouped filters") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table labels(label text, score integer)").affected();
    (void)db.raw("insert into labels values(null,1),('x',2)").affected();
    for (const auto op : {orm::compare::lt, orm::compare::le, orm::compare::gt,
                          orm::compare::ge, orm::compare::like, orm::compare::not_like}) {
      check_equal(status_of([&] {
        (void)db.select("labels").all().where("label", op, nullptr).exists<label_row>();
      }), ORM_STATUS_INVALID_ARGUMENT);
      auto named = db.select("labels").all().where("score", 2);
      const orm_condition_t term{VSTR_LIT("label"), static_cast<orm_compare_t>(op), orm_null(), {}};
      orm_error_t error;
      orm_error_init(&error);
      check_equal(orm_query_where_group(named.native_handle(), &term, 1, &error), ORM_STATUS_INVALID_ARGUMENT);
      const auto row = std::move(named).one<label_row>();
      check_equal(row->score, 2);
    }
  }

  it("uses counted text in shorthand and distinguishes SQL NULL from empty text") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table labels(label text, score integer)").affected();
    (void)db.raw("insert into labels values(null,1),('',2),('alpha',3),('alpine',4)").affected();
    auto update = db.update("labels").set("score", 10);
    const char *missing = nullptr;
    check_equal(status_of([&] { update.where("label", missing); }), ORM_STATUS_NULL_VALUE);
    check_equal(std::move(update).where("label", nullptr).affected(), UINT64_C(1));
    check_equal(db.update("labels").set("score", 20).where("label", "").affected(), UINT64_C(1));
    const auto empty = db.select<label_row>().where(&label_row::label, "").one();
    check_equal(empty->score, 20);
    const auto top = db.select("labels").all().where(VSTR_LIT("label"), orm::compare::ne, nullptr)
        .where("label", orm::compare::like, std::string_view{"al%!", 3})
        .order_by("score", orm::order::desc).first<label_row>();
    check_equal(top->score, 4);
    const auto other = db.select<label_row>().where("label", orm::compare::not_like, "al%").one();
    check_equal(other->score, 20);
    const auto label = orm::field(&label_row::label);
    char pattern[] = "al_h_!";
    const auto exclude_alpha = label.not_like(std::string_view{pattern, 5});
    pattern[0] = 'x';
    const auto alpine = db.select<label_row>().where(label.like("al%") && exclude_alpha).one();
    check_equal(alpine->score, 4);
    // NOT LIKE excludes NULL too. Only the explicit IS NULL branch adds it back.
    check_equal(db.from<label_row>().where(exclude_alpha).count(), INT64_C(2));
    check_equal(db.from<label_row>().where(exclude_alpha || label.is_null()).count(), INT64_C(3));
    check_equal(db.from<label_row>().where(label.is_not_null()).count(), INT64_C(3));
    char bytes[] = {'A', 0, 'B'};
    (void)db.insert("labels").set("label", VSTR_LIT("A\0B")).set("score", 5).affected();
    auto by_label = db.select<label_row>().where(&label_row::label, std::string_view{bytes, sizeof(bytes)});
    bytes[2] = 'X';
    check_true(std::move(by_label).exists());
    check_equal(db.remove("labels").where("score", 10).affected(), UINT64_C(1));
    const auto first = db.select("labels").all().order_by("score").first<label_row>();
    check_equal(first->score, 3);
  }
}

spec("ORM explicit synchronous queries") {
  it("pages distinct pairs after resolving ties on the second column") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table people(person_id integer, points integer)").affected();
    (void)db.raw("insert into people values(1,7),(3,9),(2,9),(3,9),(2,7)").affected();
    const auto pairs = [&](int limit, int offset) {
      return db.raw("select distinct person_id as id, points as score from people "
                    "order by points desc, person_id desc limit ? offset ?")
          .bind(limit).bind(offset);
    };
    const auto check_pairs = [](auto rows) {
      const plugin_row expected[] = {{3,9}, {2,9}, {2,7}, {1,7}};
      plugin_row row{};
      for (const auto &pair : expected) {
        check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
        check_equal(row.id, pair.id);
        check_equal(row.score, pair.score);
      }
      check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
    };
    check_pairs(pairs(5, 0).open<plugin_row>());
    auto model = db.select<plugin_row>().distinct().order_by(&plugin_row::score, orm::order::desc)
        .then_by(&plugin_row::id, orm::order::desc);
    check_pairs(std::move(model).open());
    const auto page = pairs(1, 1).one<plugin_row>();
    check_equal(page->id, 2);
    check_equal(page->score, 9L);
    auto tx = db.begin();
    auto query = db.select<plugin_row>();
    query.order_by("score", orm::order::desc)
        .then_by(std::string_view{"id!", 2}, orm::order::desc).distinct().distinct();
    const auto selected = std::move(query).limit(1).offset(1).one(tx);
    check_equal(selected->id, page->id);
    check_equal(selected->score, page->score);
    tx.rollback();
  }

  it("preserves earlier ordering on failure and checks the final list of physical columns") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table people(id integer, score integer)").affected();
    (void)db.raw("insert into people values(1,7),(2,7),(3,9)").affected();
    auto named = db.select("people").distinct().column("score");
    check_equal(status_of([&] { named.then_by("id"); }), ORM_STATUS_INVALID_STATE);
    char key[] = "id";
    named.order_by("score").then_by(key, orm::order::desc);
    key[0] = 'x';
    check_equal(status_of([&] { named.then_by("ID"); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { named.order_by("bad name"); }), ORM_STATUS_INVALID_ARGUMENT);
    const auto tied = std::move(named).column("id").first<plugin_row>();
    check_equal(tied->id, 2);
    const auto replaced = db.select("people").all().order_by("score").then_by(VSTR_LIT("id"))
        .order_by("id", orm::order::desc).first<plugin_row>();
    check_equal(replaced->id, 3);
    check_equal(status_of([&] {
      (void)db.select("people").column("id").order_by("score").distinct().first<person_key>();
    }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { db.raw("select 1").distinct(); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { db.remove("people").then_by("id"); }), ORM_STATUS_INVALID_STATE);
  }

  it("reads parameterized SQLite ranking and summary queries through the raw DTO path") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table scores(player integer, team integer, points integer)").affected();
    (void)db.raw("insert into scores values(3,1,90),(2,1,90),(1,1,99),(4,2,85),(5,3,91)").affected();
    {
      // The stable tie breaker picks player 2. Player 1 exceeds the upper bound.
      auto winners = db.raw(
          "with ranked as (select player, points, row_number() over "
          "(partition by team order by points desc, player asc) as place "
          "from scores where team in (?,?) and points between ? and ?) "
          "select player as id, points as score from ranked where place=1 "
          "order by points desc, player asc")
          .bind(1).bind(2).bind(85).bind(95).open<plugin_row>();
      plugin_row winner{};
      check_equal(winners.next(winner).kind, CFLOW_STEP_VALUE);
      check_equal(winner.id, 2);
      check_equal(winner.score, 90L);
      check_equal(winners.next(winner).kind, CFLOW_STEP_VALUE);
      check_equal(winner.id, 4);
      check_equal(winner.score, 85L);
      check_equal(winners.next(winner).kind, CFLOW_STEP_DONE);
    }
    const auto summary = db.raw(
        "select count(distinct points) as id, max(points)-min(points) as score "
        "from scores where team not in (?)").bind(3).one<plugin_row>();
    check_equal(summary->id, 3);
    check_equal(summary->score, 14L);
  }

  it("restores both the filter and its byte budget after a partially copied write key") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_parameter_bytes(2).max_predicates(2));
    (void)db.raw("create table events(tenant text, code text, score integer)").affected();
    (void)db.raw("insert into events values('a','x',10),('b','x',20),('b','y',30)").affected();
    auto update = db.update("events").set("score", 40);
    orm_key_part_t key[] = {orm_key_part(VSTR_LIT("tenant"), orm_text_v(VSTR_LIT("a"))),
                            orm_key_part(VSTR_LIT("code"), orm_text_v(VSTR_LIT("xx")))};
    check_equal(status_of([&] { update.where_key(key, 2); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(status_of([&] { (void)std::move(update).execute(); }), ORM_STATUS_INVALID_STATE);
    key[0].value = orm_text_v(VSTR_LIT("b"));
    key[1].value = orm_text_v(VSTR_LIT("x"));
    check_equal(std::move(update).where_key(key, 2).affected(), UINT64_C(1));
    const auto changed = db.raw("select 1 as id, score from events where tenant='b' and code='x'")
        .one<plugin_row>();
    check_equal(changed->score, 40L);
  }

  it("keeps the table intact when a rejected first filter is followed by an update") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table events(id integer primary key, score integer)").affected();
    (void)db.raw("insert into events values(1,10),(2,20)").affected();
    auto update = db.update("events").set("score", 0);
    const char *missing = nullptr;
    check_equal(status_of([&] { update.where("id", missing); }), ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { (void)std::move(update).affected(); }), ORM_STATUS_INVALID_STATE);
    check_not_null(update.native_handle());
    const auto saved = db.select("events").all().where("id", 1).one<plugin_row>();
    check_equal(saved->score, 10L);
    check_equal(std::move(update).where("id", 2).affected(), UINT64_C(1));
    check_null(update.native_handle());
    const auto other = db.select("events").all().where("id", 2).one<plugin_row>();
    check_equal(other->score, 0L);
  }

  it("rejects a table delete without a condition before it can run in a transaction") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table events(id integer primary key, score integer)").affected();
    (void)db.raw("insert into events values(1,10),(2,20)").affected();
    auto tx = db.begin();
    auto removal = db.remove("events");
    check_equal(status_of([&] { (void)std::move(removal).execute(tx); }), ORM_STATUS_INVALID_STATE);
    check_not_null(removal.native_handle());
    check_true(db.select("events").all().exists<plugin_row>(tx));
    check_equal(std::move(removal).all_rows().affected(tx), UINT64_C(2));
    check_false(db.select("events").all().exists<plugin_row>(tx));
    tx.rollback();
    check_true(db.select("events").all().exists<plugin_row>());
  }

  it("separates explicit whole-table writes from filters and SELECT wildcards") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table events(id integer primary key, score integer)").affected();
    (void)db.raw("insert into events values(1,10),(2,20)").affected();
    check_equal(status_of([&] { (void)db.select("events").all_rows(); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)db.insert("events").all_rows(); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)db.raw("delete from events").all_rows(); }), ORM_STATUS_INVALID_STATE);
    auto all = db.update("events").all_rows().set("score", 50);
    check_equal(status_of([&] { all.where("id", 1); }), ORM_STATUS_INVALID_STATE);
    const auto part = orm_key_part(VSTR_LIT("id"), orm_i64(2));
    check_equal(status_of([&] { all.where_key(&part, 1); }), ORM_STATUS_INVALID_STATE);
    check_equal(affected(std::move(all).execute()), UINT64_C(2));
    auto one = db.remove("events").where("id", 1);
    check_equal(status_of([&] { one.all_rows(); }), ORM_STATUS_INVALID_STATE);
    check_equal(std::move(one).affected(), UINT64_C(1));
    const auto remaining = db.select("events").all().one<plugin_row>();
    check_equal(remaining->id, 2);
    check_equal(remaining->score, 50L);
    check_equal(db.raw("delete from events").affected(), UINT64_C(1));
  }

  it("decodes canonical DTO names and distinguishes missing, duplicate and invalid rows") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    check_equal(db.raw("create table events(id integer primary key, score integer)").affected(), UINT64_C(0));
    check_equal(db.insert("events").set("id", 1).set("score", 11).affected(), UINT64_C(1));
    check_equal(db.raw("insert into events values(?,?)").bind(2).bind(22).affected(), UINT64_C(1));
    // plugin_row maps people(person_id, points). Explicit queries use id and score.
    const auto events = [&] {
      return db.select("events").column("id").column("score").order_by("id", ORM_ORDER_DESCENDING);
    };
    const auto newest = events().first<plugin_row>();
    check_equal(newest->id, 2);
    check_true(events().exists<plugin_row>());
    check_false(events().limit(0).exists<plugin_row>());
    check_false(static_cast<bool>(events().offset(2).first<plugin_row>()));
    check_equal(status_of([&] { (void)events().one<plugin_row>(); }), ORM_STATUS_CONSTRAINT);
    check_equal(status_of([&] { (void)events().limit(0).one<plugin_row>(); }), ORM_STATUS_CONSTRAINT);
    auto read = events().limit(1).offset(1);
    check_equal(status_of([&] { (void)std::move(read).affected(); }), ORM_STATUS_INVALID_ARGUMENT);
    const auto older = std::move(read).one<plugin_row>();
    check_equal(older->score, 11L);
    check_null(read.native_handle());

    constexpr std::string_view bad_second = "select 1 as id, 7 as score union all select 2, null";
    check_true(db.raw(bad_second).exists<plugin_row>());
    auto invalid = db.raw(bad_second);
    bool decode_error = false;
    try { (void)std::move(invalid).one<plugin_row>(); }
    catch (const orm::flow_error &) { decode_error = true; }
    check_true(decode_error);
    check_null(invalid.native_handle());
    db.close();
  }

  it("borrows the correct transaction and releases every cursor before rollback") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    auto other = owner.connect(memory_database());
    (void)db.raw("create table events(id integer primary key, score integer)").affected();
    auto foreign = other.begin();
    auto tx = db.begin();
    auto write = db.raw("insert into events values(?,?)").bind(1).bind(8);
    check_equal(status_of([&] { (void)std::move(write).affected(foreign); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)std::move(write).one<plugin_row>(tx); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(std::move(write).affected(tx), UINT64_C(1));
    auto read = db.raw("select id, score from events");
    check_equal(status_of([&] { (void)std::move(read).first<plugin_row>(foreign); }), ORM_STATUS_INVALID_STATE);
    const auto first = std::move(read).first<plugin_row>(tx);
    const auto only = db.select("events").all().one<plugin_row>(tx);
    check_true(db.select("events").all().exists<plugin_row>(tx));
    auto duplicate = db.insert("events").set("id", 1);
    bool failed = false;
    try { (void)std::move(duplicate).affected(tx); }
    catch (const orm::flow_error &error) {
      failed = std::string_view(error.what()).find("UNIQUE constraint") != std::string_view::npos;
    }
    check_true(failed);
    check_null(duplicate.native_handle());
    tx.rollback();
    foreign.rollback();
    check_equal(first->score, 8L);
    check_equal(only->score, 8L);
    check_false(db.select("events").all().exists<plugin_row>());
    check_equal(status_of([&] { (void)db.raw("delete from events").affected(tx); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)db.select("events").all().exists<plugin_row>(tx); }),
                ORM_STATUS_INVALID_STATE);
  }

  it("preserves the SQLite driver counts for explicit and raw commands with triggers") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table events(id integer primary key, score integer)").affected();
    (void)db.raw("create table audit_log(score integer)").affected();
    (void)db.raw("create trigger log_score after update on events begin "
                 "insert into audit_log values(new.score); end").affected();
    (void)db.insert("events").set("id", 1).set("score", 0).affected();
    check_equal(db.update("events").set("score", 1)
        .where("id", ORM_COMPARE_EQUAL, 1).affected(), UINT64_C(1));
    check_equal(db.raw("update events set score=? where id=?").bind(2).bind(1).affected(), UINT64_C(2));
    check_equal(db.remove("events").where("id", ORM_COMPARE_EQUAL, 2).affected(), UINT64_C(0));
    const auto audit = db.raw("select count(*) as id, sum(score) as score from audit_log").one<plugin_row>();
    check_equal(audit->id, 2);
    check_equal(audit->score, 3L);
  }
}

spec("ORM synchronous writes") {
  it("keeps integer additions inside the stored range and excludes NULL counters") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table counters(id integer primary key, hits integer)").affected();
    (void)db.raw("insert into counters values(1,9223372036854775805),(2,NULL)").affected();
    const auto add = [&](int id, std::uint32_t delta) {
      return db.update("counters").where("id", id).where("hits", orm::compare::le, INT64_MAX - delta)
          .increment(vstr{"hits!", 4}, delta).affected();
    };
    check_equal(add(1, 2), UINT64_C(1));
    check_equal(add(1, 1), UINT64_C(0));
    check_equal(add(2, 1), UINT64_C(0));
    const auto full = db.raw("select id from counters where hits = ? and typeof(hits) = 'integer'")
        .bind(INT64_MAX).one<person_key>();
    check_equal(full->id, 1);
    const auto missing = db.select("counters").column("id").where("hits", nullptr).one<person_key>();
    check_equal(missing->id, 2);
  }

  it("mixes named adjustments with set and preserves the original write scope on failure") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    (void)db.raw("create table items(id integer primary key, hits integer, stock integer, tag text)").affected();
    (void)db.raw("insert into items values(1,0,8,'a'),(2,4,3,'b')").affected();
    check_equal(status_of([&] { db.insert("items").increment("hits"); }), ORM_STATUS_INVALID_STATE);
    auto command = db.update("items").increment(std::string_view{"hits!", 4});
    check_equal(status_of([&] { (void)std::move(command).affected(); }), ORM_STATUS_INVALID_STATE);
    command.where("id", 1).set("tag", "sold");
    check_equal(status_of([&] { command.set("HITS", 7); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { command.increment("Tag"); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { command.set("tag", "lost"); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { command.decrement("hits"); }), ORM_STATUS_INVALID_ARGUMENT);
    for (double n : {0., -1., std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN()})
      check_equal(status_of([&] { command.decrement("stock", n); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(std::move(command).decrement("stock", 2).affected(), UINT64_C(1));
    check_equal(db.update("items").all_rows().decrement("stock").affected(), UINT64_C(2));
    check_true(db.raw("select id from items where id=1 and hits=1 and stock=5 and tag='sold'").exists<person_key>());
    check_true(db.raw("select id from items where id=2 and hits=4 and stock=2 and tag='b'").exists<person_key>());
  }

  it("combines a composite key, an expectation and two bounds on one numeric member") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_predicates(5));
    (void)db.raw("create table accounts(org integer, account_id integer, balance real, primary key(org,account_id))").affected();
    (void)db.raw("insert into accounts values(1,2,5.5),(2,2,5.5)").affected();
    auto edit = db.patch<account>(1, 2).expect(&account::balance, 5.5)
        .where(&account::balance, orm::compare::ge, 2.25)
        .where(&account::balance, orm::compare::lt, 6);
    check_equal(status_of([&] { edit.where(&account::id, orm::compare::eq, 1); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(status_of([&] { edit.increment(&account::id); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { edit.increment(&account::balance, -1); }), ORM_STATUS_OUT_OF_RANGE);
    edit.decrement(&account::balance, 2.25);
    check_equal(status_of([&] { edit.set(&account::balance, 0); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(std::move(edit).affected(), UINT64_C(1));
    check_equal(db.patch<account>(1, 2).where(&account::balance, orm::compare::lt, 3)
        .increment(&account::balance).affected(), UINT64_C(0));
    check_equal(db.patch<account>(1, 2).increment(&account::balance).affected(), UINT64_C(1));
    const auto changed = db.select<account>().where_key(1, 2).one();
    const auto peer = db.select<account>().where_key(2, 2).one();
    check_equal(changed->balance, 4.25);
    check_equal(peer->balance, 5.5);
  }

  it("checks reflected patch roles, comparison domains and integer widths before appending") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    auto edit = db.patch<profile>(1);
    check_equal(status_of([&] { edit.increment(&profile::revision); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { edit.decrement(&profile::created); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { edit.where(&profile::id, orm::compare::like, 1); }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] { edit.where(&profile::id, static_cast<orm::compare>(99), 1); }),
                ORM_STATUS_INVALID_ARGUMENT);
    stamp mark{};
    check_equal(status_of([&] { edit.where(&profile::mark, orm::compare::gt, orm_blob_t{mark, 3}); }),
                ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] { db.patch<flag_row>(1).where(&flag_row::enabled, orm::compare::lt, true); }),
                ORM_STATUS_TYPE_ERROR);
    auto score = db.patch<plugin_row>(1);
    check_equal(status_of([&] { score.increment(&plugin_row::score, UINT64_MAX); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { score.where(&plugin_row::score, orm::compare::le, UINT64_MAX); }),
                ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)std::move(score).affected(); }), ORM_STATUS_INVALID_STATE);
  }

  it("returns direct counts, propagates driver errors and leaves transaction control to the caller") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    check_equal(db.insert(plugin_row{1,10}).affected(), UINT64_C(1));
    bool duplicate = false;
    try { (void)db.insert(plugin_row{1,20}).affected(); }
    catch (const orm::flow_error &e) {
      duplicate = std::string_view(e.what()).find("UNIQUE constraint") != std::string_view::npos;
    }
    check_true(duplicate);
    check_equal(db.update(plugin_row{2,20}).affected(), UINT64_C(0));
    auto tx = db.begin();
    check_equal(db.update(plugin_row{1,11}).affected(tx), UINT64_C(1));
    check_equal(db.patch<plugin_row>(1).expect(&plugin_row::score, 10)
        .set(&plugin_row::score, 12).affected(tx), UINT64_C(0));
    check_equal(db.patch<plugin_row>(1).expect(&plugin_row::score, 11)
        .set(&plugin_row::score, 12).affected(tx), UINT64_C(1));
    check_equal(db.remove<plugin_row>(1).affected(tx), UINT64_C(1));
    tx.rollback();
    const auto stored = db.select<plugin_row>().one();
    check_equal(stored->score, 10L);
    check_equal(status_of([&] { (void)db.remove<plugin_row>(1).affected(tx); }), ORM_STATUS_INVALID_STATE);
    check_equal(db.remove<plugin_row>(1).affected(), UINT64_C(1));
    check_equal(db.remove<plugin_row>(1).affected(), UINT64_C(0));
  }

  it("copies text and bytes in patch guards and keeps guards separate from assignments") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_predicates(4));
    affected(db.raw("create table profiles(profile_id integer primary key, display_name text,"
                    "mark blob, created integer, revision integer)").execute());
    affected(db.raw("insert into profiles values(1,'A'||char(0)||'B',x'00ff01',5,8)").execute());
    auto patch = db.patch<profile>(1);
    check_equal(status_of([&] { patch.expect(&profile::revision, UINT64_MAX); }), ORM_STATUS_OUT_OF_RANGE);
    patch.expect(&profile::revision, 8);
    check_equal(status_of([&] { (void)std::move(patch).affected(); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { patch.expect(&profile::revision, 9); }), ORM_STATUS_INVALID_ARGUMENT);
    stamp original{0,255,1};
    patch.expect(&profile::name, std::string_view{"A\0B", 3})
         .expect(&profile::mark, orm_blob_t{original, sizeof(original)});
    original[1] = 0;
    check_equal(status_of([&] { patch.expect(&profile::created, 5); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(std::move(patch).set(&profile::name, "saved").affected(), UINT64_C(1));
    check_equal(db.patch<profile>(1).set(&profile::name, "lost").expect(&profile::revision, 7)
        .expect(&profile::name, "saved").affected(), UINT64_C(0));
    std::string pattern = "sav%";
    auto guard = db.patch<profile>(1).where(&profile::name, orm::compare::like, std::string_view(pattern))
        .where(&profile::revision, orm::compare::ge, 8);
    pattern.assign("no%");
    check_equal(std::move(guard).set(&profile::name, "saved!").affected(), UINT64_C(1));
    const auto stored = db.select<profile>().one();
    check_equal(stored->name, "saved!");
    check_equal(stored->revision, 8);
  }

  it("restores the operation and byte budgets when staging a range fails midway") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_result_rows(3).max_result_bytes(3 * sizeof(label_row) + 3));
    affected(db.raw("create table labels(label text primary key, score integer)").execute());
    orm::unit_of_work work(db);
    std::array<label_row, 0> empty{};
    work.insert_many(empty);
    label_row first{tstr_new_len("a",1), 1};
    work.insert(first);
    cmeta_data_value_destroy(&orm::row_data<label_row>(), &first);
    label_row input[] = {{tstr_new_len("b",1),2}, {tstr_new_len("cd",2),3}};
    check_equal(status_of([&] { work.insert_many(input); }), ORM_STATUS_LIMIT_EXCEEDED);
    cmeta_data_value_destroy(&orm::row_data<label_row>(), &input[1]);
    input[1] = label_row{tstr_new_len("c",1),3};
    work.insert_many(input);
    for (auto &row : input) cmeta_data_value_destroy(&orm::row_data<label_row>(), &row);
    check_equal(db.from<label_row>().count(), INT64_C(0));
    check_equal(work.commit(), std::size_t{3});
    check_equal(status_of([&] { work.insert_many(empty); }), ORM_STATUS_INVALID_STATE);
    check_equal(db.from<label_row>().count(), INT64_C(3));
    const auto saved = db.select<label_row>().where_key("c").one();
    check_equal(saved->score, 3);
  }

  it("rolls back all staged rows on a late duplicate and never replays a failed commit") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_result_rows(3));
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    orm::session batch(db);
    batch.insert(plugin_row{1,10});
    const std::vector<plugin_row> too_many{{2,20},{3,30},{4,40}};
    check_equal(status_of([&] { batch.insert_many(too_many); }), ORM_STATUS_LIMIT_EXCEEDED);
    batch.insert_many(std::vector<plugin_row>{{2,20},{1,30}});
    bool failed = false;
    try { (void)batch.commit(); } catch (const orm::flow_error &) { failed = true; }
    check_true(failed);
    check_equal(status_of([&] { (void)batch.commit(); }), ORM_STATUS_INVALID_STATE);
    check_equal(db.from<plugin_row>().count(), INT64_C(0));
  }
}

spec("ORM synchronous reads") {
  it("round-trips typed Boolean writes and keeps integer columns distinct") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table flags(id integer primary key, is_enabled integer)").execute());
    check_equal(db.insert(flag_row{1, true}).affected(), UINT64_C(1));
    check_equal(db.insert(flag_row{2, false}).affected(), UINT64_C(1));
    const auto enabled = orm::field(&flag_row::enabled);
    const auto on = db.select<flag_row>().where(enabled == true).one();
    check_equal(on->id, 1);
    check_true(on->enabled);
    const auto off = db.select<flag_row>().where(enabled == false).one();
    check_equal(off->id, 2);
    check_false(off->enabled);
    const auto filtered = db.select<flag_row>().where(enabled.not_in(std::vector<bool>{false})).one();
    check_equal(filtered->id, 1);
    check_equal(db.patch<flag_row>(1).expect(&flag_row::enabled, true)
        .set(&flag_row::enabled, false).affected(), UINT64_C(1));
    check_equal(db.from<flag_row>().where(enabled == false).count(), INT64_C(2));
    const auto projected = db.from<flag_row>().where(orm::field(&flag_row::id) == 1)
        .project(orm::as(&flag_row::enabled, &flag_row::enabled),
                 orm::as(&flag_row::id, &flag_row::id)).one();
    check_false(projected->enabled);
    check_equal(projected->id, 1);
  }

  it("rejects noncanonical Boolean storage instead of treating nonzero as true") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table flags(id integer primary key, is_enabled)").execute());
    affected(db.raw("insert into flags values(1,2),(2,-1),(3,'1'),(4,NULL),(5,1.0)").execute());
    for (int id = 1; id <= 5; ++id) {
      auto rows = db.select<flag_row>().where_key(id).open();
      flag_row row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_ERROR);
    }
  }

  it("distinguishes empty, first and exactly one within the requested page") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    auto empty = db.select<plugin_row>().first();
    check_false(static_cast<bool>(empty));
    check_equal(status_of([&] { (void)*empty; }), ORM_STATUS_INVALID_STATE);
    check_false(db.select<plugin_row>().exists());
    check_equal(status_of([&] { (void)db.select<plugin_row>().one(); }), ORM_STATUS_CONSTRAINT);
    affected(db.raw("insert into people values(1,10),(2,20),(3,30)").execute());
    const auto ordered = [&] {
      return db.select<plugin_row>().order_by(&plugin_row::id, ORM_ORDER_DESCENDING);
    };
    const auto top = ordered().first();
    check_equal(top->id, 3);
    check_true(ordered().exists());
    check_false(ordered().limit(0).exists());
    check_false(static_cast<bool>(ordered().offset(3).first()));
    check_equal(status_of([&] { (void)ordered().one(); }), ORM_STATUS_CONSTRAINT);
    const auto page = ordered().limit(1).offset(1).one();
    check_equal(page->id, 2);
    const auto last = ordered().offset(2).one();
    check_equal(last->id, 1);
    db.close();
  }

  it("keeps owned text and bytes at one address after moves and driver teardown") {
    auto item = [] {
      auto owner = sqlite_runtime();
      auto db = owner.connect(memory_database());
      affected(db.raw("create table profiles(profile_id integer primary key, display_name text,"
                      "mark blob, created integer, revision integer)").execute());
      affected(db.raw("insert into profiles values(1,'A'||char(0)||'B',x'00ff01',5,8)").execute());
      return db.select<profile>().where_key(1).one();
    }();
    const auto *address = &*item;
    auto moved = std::move(item);
    check_false(static_cast<bool>(item));
    check_true(&*moved == address);
    check_equal(tstr_len(moved->name), std::size_t{3});
    check_true(std::memcmp(moved->name, "A\0B", 3) == 0);
    check_equal(moved->mark[1], 255);
  }

  it("does not interpret a failed first or second decode as an empty or unique result") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table labels(label text, score integer)").execute());
    affected(db.raw("insert into labels values('a',10),('b',NULL)").execute());
    const auto labels = [&] {
      return db.select<label_row>().order_by(&label_row::label, ORM_ORDER_ASCENDING);
    };
    check_true(labels().exists());
    const auto first = labels().first();
    check_equal(first->score, 10);
    bool failed = false;
    try { (void)labels().one(); } catch (const orm::flow_error &) { failed = true; }
    check_true(failed);
    failed = false;
    try { (void)labels().offset(1).exists(); } catch (const orm::flow_error &) { failed = true; }
    check_true(failed);
    affected(db.raw("update labels set score=20 where label='b'").execute());
    check_equal(status_of([&] { (void)labels().one(); }), ORM_STATUS_CONSTRAINT);
    check_equal(db.from<label_row>().count(), INT64_C(2));
    db.close();
  }

  it("borrows the transaction for every read and leaves rollback to its caller") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    auto tx = db.begin();
    affected(db.insert(plugin_row{1,11}).execute(tx));
    check_true(db.select<plugin_row>().exists(tx));
    const auto first = db.select<plugin_row>().first(tx);
    const auto only = db.select<plugin_row>().where_key(1).one(tx);
    check_equal(db.from<plugin_row>().count(tx), INT64_C(1));
    tx.rollback();
    check_equal(first->score, 11L);
    check_equal(only->score, 11L);
    check_false(db.select<plugin_row>().exists());
    check_equal(db.from<plugin_row>().count(), INT64_C(0));
    check_equal(status_of([&] { (void)db.select<plugin_row>().one(tx); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)db.from<plugin_row>().count(tx); }), ORM_STATUS_INVALID_STATE);
  }
}

spec("ORM identity map") {
  it("ends a session after a failed commit even when the original connection returns") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.insert(plugin_row{1, 10}).execute());
    orm::session edits(db);
    auto *local = edits.find<plugin_row>(1);
    check_not_null(local);
    local->score = 11;
    edits.insert(plugin_row{2, 20});
    auto moved = std::move(db);
    check_equal(status_of([&] { edits.commit(); }), ORM_STATUS_INVALID_STATE);
    db = std::move(moved);
    check_equal(local->score, 11L);
    const auto repeated = status_of([&] { edits.commit(); });
    const auto stored = db.select<plugin_row>().where_key(1).one();
    check_equal(stored->score, 10L);
    check_false(db.select<plugin_row>().where_key(2).exists());
    check_equal(repeated, ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)edits.find<plugin_row>(1); }), ORM_STATUS_INVALID_STATE);
  }

  it("rejects cached reads and clean commits after connection close") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.insert(plugin_row{1, 10}).execute());
    orm::session edits(db);
    auto *saved = edits.find<plugin_row>(1);
    check_not_null(saved);
    db.close();
    const auto cached = status_of([&] { (void)edits.find<plugin_row>(1); });
    check_equal(status_of([&] { edits.commit(); }), ORM_STATUS_INVALID_STATE);
    check_equal(cached, ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { orm::session closed(db); }), ORM_STATUS_INVALID_STATE);
    check_equal(saved->score, 10L);
  }

  it("keeps the session usable when a dependent command prevents close") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.insert(plugin_row{1, 10}).execute());
    orm::session edits(db);
    auto *local = edits.find<plugin_row>(1);
    edits.insert(plugin_row{2, 20});
    check_equal(status_of([&] { db.close(); }), ORM_STATUS_BUSY);
    check_true(edits.find<plugin_row>(1) == local);
    local->score = 12;
    check_equal(edits.commit(), std::size_t{2});
    const auto saved = db.select<plugin_row>().where_key(1).one();
    check_equal(saved->score, 12L);
    db.close();
  }

  it("observes a native close before admitting borrowed rows or serving cached entities") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.insert(plugin_row{1, 10}).execute());
    orm::session edits(db);
    auto *local = edits.find<plugin_row>(1);
    check_not_null(local);
    local->score = 11;
    orm::unit_of_work pending(db);
    plugin_row borrowed{2, 20};
    check_equal(orm_connection_close(db.native_handle(), nullptr), ORM_STATUS_OK);
    check_equal(status_of([&] { pending.track(borrowed); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)edits.find<plugin_row>(1); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { edits.commit(); }), ORM_STATUS_INVALID_STATE);
    check_equal(local->score, 11L);
    check_equal(edits.size(), std::size_t{1});
    db.close();
  }

  it("reuses a typed key without reading again and leaves misses uncached") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    orm::session session(db);
    check_null(session.find<plugin_row>(7));
    check_equal(session.size(), std::size_t{0});
    affected(db.insert(plugin_row{7,10}).execute());
    auto *first = session.find<plugin_row>(7u);
    check_not_null(first);
    first->score = 20;
    affected(db.remove<plugin_row>(7).execute());
    check_true(session.find<plugin_row>(7) == first);
    check_equal(first->score, 20L);
    check_equal(status_of([&] { (void)session.find<person_key>(7); }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] { (void)session.find<plugin_row>(UINT64_MAX); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)session.find<plugin_row>(nullptr); }), ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { session.commit(); }), ORM_STATUS_CONSTRAINT);
    check_equal(first->score, 20L);
    check_equal(status_of([&] { (void)session.find<plugin_row>(7); }), ORM_STATUS_INVALID_STATE);
  }

  it("reuses objects in query order without replacing local edits and commits once") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.raw("insert into people values(1,10),(2,20),(3,30)").execute());
    orm::session session(db);
    auto *first = session.find<plugin_row>(1);
    check_not_null(first);
    first->score = 11;
    auto rows = session.load(db.select<plugin_row>().where(orm::field(&plugin_row::id) <= 2)
        .order_by(&plugin_row::id, ORM_ORDER_DESCENDING));
    check_equal(rows.size(), std::size_t{2});
    check_true(rows.at(1) == first);
    check_equal(rows.at(1)->score, 11L);
    check_true(session.find<plugin_row>(2) == rows.at(0));
    rows.at(0)->score = 22;
    session.remove<plugin_row>(3);
    session.insert(plugin_row{4,40});
    check_equal(session.size(), std::size_t{2});
    check_equal(session.commit(), std::size_t{4});
    check_equal(status_of([&] { session.commit(); }), ORM_STATUS_INVALID_STATE);
    check_equal(first->score, 11L);
    orm::session next(db);
    check_equal(next.find<plugin_row>(1)->score, 11L);
    check_equal(next.find<plugin_row>(2)->score, 22L);
    check_null(next.find<plugin_row>(3));
    check_equal(next.find<plugin_row>(4)->score, 40L);
  }

  it("restores the old map, pending edits and budget after a partial load is rejected") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_result_rows(3));
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.raw("insert into people values(1,10),(2,20),(3,30),(4,40)").execute());
    orm::session session(db);
    auto *first = session.find<plugin_row>(1);
    first->score = 11;
    session.insert(plugin_row{5,50});
    check_equal(status_of([&] { (void)session.load(db.select<plugin_row>()
        .where(orm::field(&plugin_row::id) >= 2)); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(session.size(), std::size_t{1});
    check_true(first == session.find<plugin_row>(1));
    check_equal(session.find<plugin_row>(4)->score, 40L);
    check_equal(session.commit(), std::size_t{2});
    orm::session next(db);
    check_equal(next.find<plugin_row>(1)->score, 11L);
    check_equal(next.find<plugin_row>(5)->score, 50L);
  }

  it("rejects a foreign selection, a mutable key, a keyless model and duplicate stored keys") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    auto other = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer, points integer)").execute());
    affected(db.raw("insert into people values(1,10),(2,20),(2,30)").execute());
    orm::session session(db);
    check_equal(status_of([&] { (void)session.load(other.select<plugin_row>()); }),
                ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { (void)session.load(db.select<ledger>()); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)session.find<plugin_row>(2); }), ORM_STATUS_CONSTRAINT);
    check_equal(status_of([&] { (void)session.load(db.select<plugin_row>()); }), ORM_STATUS_CONSTRAINT);
    check_equal(session.size(), std::size_t{0});
    auto *first = session.find<plugin_row>(1);
    first->id = 3;
    check_equal(status_of([&] { (void)session.find<plugin_row>(1); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { session.commit(); }), ORM_STATUS_INVALID_ARGUMENT);
  }

  it("accounts for both snapshot and native storage and releases discarded edits without SQL") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_result_bytes(2 * sizeof(plugin_row)));
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.raw("insert into people values(1,10),(2,20)").execute());
    orm::session session(db);
    auto *row = session.find<plugin_row>(1);
    row->score = 19;
    check_equal(status_of([&] { (void)session.find<plugin_row>(2); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(session.size(), std::size_t{1});
    session.discard();
    check_equal(row->score, 19L);
    check_equal(status_of([&] { session.commit(); }), ORM_STATUS_INVALID_STATE);
    orm::session next(db);
    check_equal(next.find<plugin_row>(1)->score, 10L);
  }
}

spec("ORM unit of work") {
  it("commits inserts, composite key changes and deletes in registration order") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table accounts(org integer, account_id integer, balance real,"
                    " primary key(org,account_id))").execute());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.raw("insert into accounts values(1,2,8.5),(2,1,3.0)").execute());
    affected(db.insert(plugin_row{7, 30}).execute());
    account before{1,2,8.5};
    plugin_row replacement{7, 40};
    orm::unit_of_work work(db);
    work.remove<plugin_row>(7);
    work.track(before);
    work.insert(replacement);
    replacement.score = 99;
    before.balance = 10.25;
    check_equal(work.commit(), std::size_t{3});
    check_equal(status_of([&] { work.commit(); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { work.track(before); }), ORM_STATUS_INVALID_STATE);
    {
      auto rows = db.select<account>().order_by(&account::tenant, ORM_ORDER_ASCENDING).open();
      account row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.balance, 10.25);
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.balance, 3.0);
    }
    auto rows = db.select<plugin_row>().where_key(7).open();
    plugin_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.score, 40L);
  }

  it("owns original text and bytes and only updates changed columns") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table profiles(profile_id integer primary key, display_name text,"
                    " mark blob, created integer, revision integer)").execute());
    affected(db.raw("insert into profiles values(1,'A'||char(0)||'B',x'00ff01',5,8)").execute());
    profile row{1, tstr_new_len("A\0B", 3), {0,255,1}, 5, 8};
    check_not_null(row.name);
    orm::unit_of_work first(db);
    first.track(row);
    row.name[2] = 'C';
    row.mark[1] = 9;
    check_equal(first.commit(), std::size_t{1});
    orm::unit_of_work second(db);
    second.track(row);
    row.mark[2] = 7;
    affected(db.raw("update profiles set display_name='elsewhere'"
                    " where display_name='A'||char(0)||'C' and mark=x'000901'").execute());
    affected(db.raw("create trigger forbid_name before update of display_name on profiles"
                    " begin select raise(abort,'unexpected name assignment'); end").execute());
    check_equal(second.commit(), std::size_t{1});
    cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
    auto rows = db.select<profile>().open();
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.name, "elsewhere");
    check_equal(row.mark[2], 7);
    cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
  }

  it("rolls back earlier writes on stale data and never retries a consumed batch") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.raw("insert into people values(1,10),(2,20)").execute());
    plugin_row first{1,10}, second{2,20};
    orm::unit_of_work work(db);
    work.track(first);
    work.track(second);
    first.score = 11;
    second.score = 21;
    affected(db.patch<plugin_row>(2).set(&plugin_row::score, 42).execute());
    check_equal(status_of([&] { work.commit(); }), ORM_STATUS_CONSTRAINT);
    check_equal(status_of([&] { work.commit(); }), ORM_STATUS_INVALID_STATE);
    check_equal(first.score, 11L);
    auto rows = db.select<plugin_row>().order_by(&plugin_row::id, ORM_ORDER_ASCENDING).open();
    plugin_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.score, 10L);
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.score, 42L);
  }

  it("preserves a trigger rollback error and releases the consumed session transaction") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.raw("create trigger reject_score before insert on people when new.points < 0 "
                    "begin select raise(rollback,'negative score'); end").execute());
    orm::session edits(db);
    edits.insert(plugin_row{1, 10});
    edits.insert(plugin_row{2, -1});
    bool rejected = false;
    try { edits.commit(); }
    catch (const orm::flow_error &error) {
      rejected = std::string_view(error.what()).find("negative score") != std::string_view::npos;
    }
    check_true(rejected);
    check_equal(status_of([&] { edits.commit(); }), ORM_STATUS_INVALID_STATE);
    orm::session next(db);
    check_null(next.find<plugin_row>(1));
    check_null(next.find<plugin_row>(2));
    next.insert(plugin_row{1, 20});
    check_equal(next.commit(), std::size_t{1});
  }

  it("keeps a rolled back RETURNING cursor's handle out of the next transaction") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    auto previous = db.begin();
    affected(db.insert(plugin_row{1, 10}).execute(previous));
    {
      auto rows = db.raw("insert or rollback into people values(1, 11) "
                         "returning person_id as id, points as score").open<plugin_row>(previous);
      plugin_row row{};
      const auto step = rows.next(row);
      check_equal(step.kind, CFLOW_STEP_ERROR);
      check_true(step.error && std::string_view(step.error).find("UNIQUE constraint") != std::string_view::npos);
    }
    check_equal(status_of([&] { previous.commit(); }), ORM_STATUS_INVALID_STATE);
    auto current = db.begin();
    affected(db.insert(plugin_row{2, 20}).execute(current));
    {
      auto stale = db.insert(plugin_row{3, 30}).execute(previous);
      orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
      check_equal(stale.next(result).kind, CFLOW_STEP_ERROR);
    }
    previous.rollback();
    check_equal(orm_transaction_check(previous.native_handle(), db.native_handle(), nullptr),
                ORM_STATUS_INVALID_STATE);
    check_equal(orm_transaction_check(current.native_handle(), db.native_handle(), nullptr),
                ORM_STATUS_OK);
    check_equal(status_of([&] { previous.rollback(); }), ORM_STATUS_INVALID_STATE);
    current.commit();
    orm::session verify(db);
    check_null(verify.find<plugin_row>(1));
    auto *kept = verify.find<plugin_row>(2);
    check_not_null(kept);
    check_equal(kept->score, 20L);
    check_null(verify.find<plugin_row>(3));
  }

  it("keeps prior writes and permits commit after a statement-only constraint abort") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    auto tx = db.begin();
    affected(db.insert(plugin_row{1, 10}).execute(tx));
    {
      auto duplicate = db.insert(plugin_row{1, 11}).execute(tx);
      orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
      check_equal(duplicate.next(result).kind, CFLOW_STEP_ERROR);
    }
    affected(db.insert(plugin_row{2, 20}).execute(tx));
    tx.commit();
    orm::session verify(db);
    auto rows = verify.load(db.select<plugin_row>().order_by(&plugin_row::id, ORM_ORDER_ASCENDING));
    check_equal(rows.size(), std::size_t{2});
    check_equal(rows.at(0)->score, 10L);
    check_equal(rows.at(1)->score, 20L);
  }

  it("propagates deferred constraint failures at commit and releases the transaction") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table scores(id integer primary key)").execute());
    affected(db.raw("create table people(person_id integer primary key, points integer"
                    " references scores(id) deferrable initially deferred)").execute());
    orm::unit_of_work work(db);
    work.insert(plugin_row{7,10});
    check_equal(status_of([&] { work.commit(); }), ORM_STATUS_CONSTRAINT);
    check_equal(status_of([&] { work.commit(); }), ORM_STATUS_INVALID_STATE);
    affected(db.raw("insert into scores values(10)").execute());
    orm::unit_of_work next(db);
    next.insert(plugin_row{7,10});
    check_equal(next.commit(), std::size_t{1});
  }

  it("rejects a nonunique update and rolls back a failed command publisher") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer, points integer check(points>0))").execute());
    affected(db.raw("insert into people values(1,10),(1,10)").execute());
    plugin_row row{1,10};
    orm::unit_of_work ambiguous_key(db);
    ambiguous_key.track(row);
    row.score = 11;
    check_equal(status_of([&] { ambiguous_key.commit(); }), ORM_STATUS_CONSTRAINT);
    orm::unit_of_work invalid(db);
    invalid.insert(plugin_row{2,20});
    invalid.insert(plugin_row{3,-1});
    bool failed = false;
    try { invalid.commit(); }
    catch (const orm::flow_error &) { failed = true; }
    check_true(failed);
    auto rows = db.select<plugin_row>().open();
    for (int i = 0; i < 2; ++i) {
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.id, 1);
      check_equal(row.score, 10L);
    }
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("rejects non-finite values and refuses a moved connection") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    account input{1,2,3};
    orm::unit_of_work work(db);
    work.track(input);
    input.balance = std::numeric_limits<double>::quiet_NaN();
    check_equal(status_of([&] { work.commit(); }), ORM_STATUS_OUT_OF_RANGE);
    orm::unit_of_work pending(db);
    pending.insert(plugin_row{5,8});
    auto next = std::move(db);
    check_equal(status_of([&] { pending.commit(); }), ORM_STATUS_INVALID_STATE);
    // A failed commit must release the staged query without an explicit discard.
    next.close();
    check_equal(status_of([&] { pending.commit(); }), ORM_STATUS_INVALID_STATE);
  }

  it("rejects immutable edits, repeated identities and keyless records before any SQL") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    profile row{1, tstr_new_len("keep",4), {}, 2, 8};
    for (int profile::*member : {&profile::id, &profile::created, &profile::revision}) {
      orm::unit_of_work work(db);
      work.track(row);
      ++(row.*member);
      check_equal(status_of([&] { work.commit(); }), ORM_STATUS_INVALID_ARGUMENT);
      --(row.*member);
    }
    cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
    plugin_row original{1,3}, same{1,8};
    ledger no_key{};
    orm::unit_of_work clean(db);
    clean.track(original);
    check_equal(status_of([&] { clean.track(same); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { clean.track(no_key); }), ORM_STATUS_INVALID_STATE);
    original.score = 8;
    original.score = 3;
    auto tx = db.begin();
    check_equal(clean.commit(), std::size_t{0});
    tx.rollback();
    orm::unit_of_work abandoned(db);
    abandoned.insert(original);
    abandoned.discard();
    check_equal(status_of([&] { abandoned.commit(); }), ORM_STATUS_INVALID_STATE);
  }

  it("bounds registration and keeps the queue intact when a snapshot is rejected") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_result_rows(1).max_result_bytes(sizeof(profile) + 3));
    profile row{1,tstr_new_len("four",4),{},1,1};
    orm::unit_of_work work(db);
    check_equal(status_of([&] { work.track(row); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(status_of([&] { work.insert(row); }), ORM_STATUS_LIMIT_EXCEEDED);
    cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
    plugin_row person{1,0};
    work.track(person);
    check_equal(status_of([&] { work.remove<plugin_row>(1); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(work.commit(), std::size_t{0});
  }
}

spec("ORM reflected models") {
  it("mixes C++ and Salts views without borrowing query inputs past the call") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table labels(label text primary key, score integer)").execute());
    char fields[] = "labels!label!score!";
    const std::string_view table{fields, 6}, label{fields + 7, 5};
    const vstr score{fields + 13, 5};
    char bytes[] = {'A', 0, 'B'};
    const auto key = vstr_from_buf(bytes, sizeof(bytes));
    const std::string_view cpp_key{bytes, sizeof(bytes)};
    auto insert = db.insert(table).set(label, cpp_key).set(score, 7);
    auto update = db.update(table).set(score, 9).where(label, ORM_COMPARE_EQUAL, key);
    auto scan = db.select(table).column(label).column(score)
        .where(label, ORM_COMPARE_EQUAL, key).order_by(score, ORM_ORDER_ASCENDING);
    auto by_name = db.select<label_row>().where(label, ORM_COMPARE_EQUAL, key)
        .order_by(score, ORM_ORDER_ASCENDING);
    auto condition = orm::field(&label_row::label) == cpp_key;
    fields[0] = fields[7] = fields[13] = bytes[2] = 'z';
    check_equal(affected(std::move(insert).execute()), UINT64_C(1));
    check_equal(affected(std::move(update).execute()), UINT64_C(1));
    const auto stored = std::move(by_name).one();
    check_true(tstr_eq_v(stored->label, VSTR_LIT("A\0B")));
    check_equal(stored->score, 9);
    check_equal(db.from<label_row>().where(condition).count(), INT64_C(1));
    auto rows = std::move(scan).open<label_row>();
    label_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_true(tstr_eq_v(row.label, VSTR_LIT("A\0B")));
    cmeta_data_value_destroy(&orm::row_data<label_row>(), &row);
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
    check_equal(affected(db.remove("labels")
        .where("label", ORM_COMPARE_EQUAL, tstr_to_v(stored->label)).execute()), UINT64_C(1));
  }

  it("rejects malformed views before binding or looking up a cached key") {
    const vstr invalid{nullptr, 1};
    check_equal(status_of([&] { (void)orm::key("id", invalid); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { (void)orm::column(invalid, "name"); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { (void)orm::config(invalid); }), ORM_STATUS_INVALID_ARGUMENT);
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_parameters(1).max_parameter_bytes(2));
    affected(db.raw("create table labels(label text primary key, score integer)").execute());
    auto insert = db.raw("insert into labels values(?1, 1)");
    check_equal(status_of([&] { insert.bind(invalid); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { insert.bind(std::string_view{"A\0B", 3}); }), ORM_STATUS_LIMIT_EXCEEDED);
    affected(std::move(insert).bind(vstr{}).execute());
    orm::session cache(db);
    check_not_null(cache.find<label_row>(vstr{}));
    check_equal(status_of([&] { (void)cache.find<label_row>(invalid); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { (void)(orm::field(&label_row::label) == invalid); }),
                ORM_STATUS_INVALID_ARGUMENT);
    auto query = db.select<label_row>();
    check_equal(status_of([&] { query.where(invalid, ORM_COMPARE_EQUAL, 1); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { query.order_by(std::string_view{"score\0!", 7}, ORM_ORDER_ASCENDING); }),
                ORM_STATUS_INVALID_ARGUMENT);
    check_true(std::move(query).where_key(vstr{}).exists());
  }

  it("rejects a null C-string filter before a write can match empty text") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table labels(label text primary key, score integer)").execute());
    affected(db.raw("insert into labels values('',1)").execute());
    const char *missing = nullptr;
    const auto status = status_of([&] {
      affected(db.update("labels").set("score", 9).where("label", ORM_COMPARE_EQUAL, missing).execute());
    });
    const auto stored = db.select<label_row>().where_key("").one();
    check_equal(stored->score, 1);
    check_equal(status, ORM_STATUS_NULL_VALUE);
  }

  it("rejects a null string binding without consuming the next parameter") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_parameters(2));
    auto query = db.raw("select ?1 as id, (?2 = 'abc') as score").bind(7);
    char *missing = nullptr;
    check_equal(status_of([&] { query.bind(missing); }), ORM_STATUS_NULL_VALUE);
    char text[] = "abc";
    query.bind(text);
    text[0] = 'z';
    auto rows = std::move(query).open<plugin_row>();
    plugin_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 7);
    check_equal(row.score, 1L);
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("leaves named assignments and predicates usable after rejecting null string pointers") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_parameters(2).max_predicates(1));
    affected(db.raw("create table labels(label text primary key, score integer)").execute());
    auto insert = db.insert("labels").set("score", 7);
    const char *missing = nullptr;
    check_equal(status_of([&] { insert.set("label", missing); }), ORM_STATUS_NULL_VALUE);
    const char *label = "stored";
    check_equal(affected(std::move(insert).set("label", label).execute()), std::uint64_t{1});
    auto selection = db.select<label_row>();
    char *mutable_missing = nullptr;
    check_equal(status_of([&] { selection.where("label", ORM_COMPARE_EQUAL, mutable_missing); }),
                ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { (void)(orm::field(&label_row::label) == missing); }),
                ORM_STATUS_NULL_VALUE);
    const auto stored = std::move(selection).where("label", ORM_COMPARE_EQUAL, label).one();
    check_equal(stored->score, 7);
  }

  it("keeps explicit NULL and empty text separate in assignments and filters") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table notes(id integer primary key, body text, score integer)").execute());
    affected(db.insert("notes").set("id", 1).set("body", nullptr).execute());
    affected(db.insert("notes").set("id", 2).set("body", "").execute());
    check_equal(affected(db.update("notes").set("score", 7)
        .where("body", ORM_COMPARE_EQUAL, orm_null()).execute()), std::uint64_t{1});
    check_equal(affected(db.update("notes").set("score", 9)
        .where("body", ORM_COMPARE_EQUAL, std::string_view{}).execute()), std::uint64_t{1});
    auto rows = db.select("notes").column("id").column("score")
        .order_by("id", ORM_ORDER_ASCENDING).open<plugin_row>();
    plugin_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 1);
    check_equal(row.score, 7L);
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 2);
    check_equal(row.score, 9L);
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("uses the same checked text key for patch, session lookup and staged deletion") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table labels(label text primary key, score integer)").execute());
    affected(db.raw("insert into labels values('',1),('A'||char(0)||'B',2)").execute());
    const char *missing = nullptr;
    check_equal(status_of([&] { (void)db.patch<label_row>(missing); }), ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { (void)db.patch<label_row>(); }), ORM_STATUS_INVALID_ARGUMENT);
    orm::unit_of_work work(db);
    check_equal(status_of([&] { work.remove<label_row>(missing); }), ORM_STATUS_NULL_VALUE);
    work.remove<label_row>(VSTR_LIT("A\0B"));
    check_equal(work.commit(), std::size_t{1});
    check_equal(affected(db.patch<label_row>(vstr{}).set(&label_row::score, 9).execute()),
                std::uint64_t{1});
    orm::session verify(db);
    auto *empty = verify.find<label_row>("");
    check_not_null(empty);
    check_equal(empty->score, 9);
    check_null(verify.find<label_row>(std::string_view("A\0B", 3)));
  }

  it("rejects a NaN SQLite parameter without replacing the stored value with SQL NULL") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table accounts(org integer, account_id integer, balance real,"
                    " primary key(org,account_id))").execute());
    affected(db.insert(account{1,2,3.5}).execute());
    bool rejected = false;
    try {
      affected(db.patch<account>(1,2).set(&account::balance,
          std::numeric_limits<double>::quiet_NaN()).execute());
    } catch (const orm::flow_error &error) {
      rejected = std::string_view(error.what()).find("NaN") != std::string_view::npos;
    }
    {
      auto nulls = db.select<account>().where(orm::field(&account::balance).is_null()).open();
      account row{};
      check_equal(nulls.next(row).kind, CFLOW_STEP_DONE);
    }
    check_true(rejected);
    auto rows = db.select<account>().where_key(1,2).open();
    account row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.balance, 3.5);
  }

  it("preserves parentheses across chained filters, mapped order and key constraints") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    affected(db.raw("insert into people values (1, 10), (2, 20), (3, 30), (4, 40)").execute());
    const auto id = orm::field(&plugin_row::id);
    const auto score = orm::field(&plugin_row::score);
    const auto ends = (id == 1) || (score >= 30);
    {
      auto rows = db.select<plugin_row>().where(ends && ((score < 40) || (id == 2)))
          .where(score.is_not_null()).order_by(&plugin_row::score, ORM_ORDER_DESCENDING).open();
      plugin_row row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.id, 3);
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.id, 1);
      check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
    }
    auto rows = db.select<plugin_row>().where(ends).where_key(4).open();
    plugin_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 4);
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("owns saved text and blob predicates and patches only requested fields") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table profiles(profile_id integer primary key, display_name text,"
                    "mark blob, created integer, revision integer)").execute());
    affected(db.raw("insert into profiles values(1, 'Alice', x'00ff01', 5, 8),"
                    "(2, 'Bob', x'00ff01', 6, 9)").execute());
    auto filter = [] {
      const stamp original{0, 255, 1};
      return (orm::field(&profile::name).like(std::string("Ali%")) &&
              orm::field(&profile::mark) == orm_blob_t{original, sizeof(original)}) ||
             orm::field(&profile::name).is_null();
    }();
    const auto saved = filter;
    {
      auto rows = db.select<profile>().where(saved).open();
      profile row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.id, 1);
      cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
      check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
    }
    auto patch = db.patch<profile>(1).set(&profile::name, std::string("A\0B", 3));
    check_equal(affected(std::move(patch).execute()), std::uint64_t{1});
    const auto name = orm::field(&profile::name);
    auto rows = db.select<profile>().where(name == std::string_view("A\0B", 3)).open();
    profile row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 1);
    check_equal(row.mark[1], 255);
    check_equal(row.created, 5);
    check_equal(row.revision, 8);
    cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("admits only writable patch fields, preserves the builder on error and honors rollback") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table profiles(profile_id integer primary key, display_name text,"
                    "mark blob, created integer, revision integer)").execute());
    affected(db.raw("insert into profiles values(1, 'old', x'000001', 5, 8)").execute());
    auto tx = db.begin();
    auto patch = db.patch<profile>(1);
    check_equal(status_of([&] { (void)std::move(patch).execute(tx); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { patch.set(&profile::id, 9); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { patch.set(&profile::created, 9); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { patch.set(&profile::revision, 2); }), ORM_STATUS_INVALID_ARGUMENT);
    stamp bytes{1, 2, 3};
    check_equal(status_of([&] { patch.set(&profile::mark, orm_blob_t{bytes, 2}); }),
                ORM_STATUS_INVALID_ARGUMENT);
    patch.set(&profile::mark, orm_blob_t{bytes, sizeof(bytes)}).set(&profile::name, "new");
    bytes[0] = 99;
    check_equal(status_of([&] { patch.set(&profile::name, "twice"); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(affected(std::move(patch).execute(tx)), std::uint64_t{1});
    {
      auto rows = db.select<profile>().where(orm::field(&profile::name) == "new").open(tx);
      profile row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.mark[0], 1);
      cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
    }
    tx.rollback();
    auto rows = db.select<profile>().where_key(1).open();
    profile row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.name, "old");
    check_equal(row.mark[0], 0);
    cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
  }

  it("checks member ranges and every composite key before patching") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    check_equal(status_of([&] { (void)db.patch<ledger>(1); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)db.patch<account>(1); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { (void)db.patch<account>(1, nullptr); }), ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { (void)(orm::field(&account::id) == UINT64_MAX); }), ORM_STATUS_OUT_OF_RANGE);
    int account::*missing = nullptr;
    check_equal(status_of([&] { (void)orm::field(missing); }), ORM_STATUS_INVALID_ARGUMENT);
    affected(db.raw("create table accounts(org integer, account_id integer, balance real,"
                    "primary key(org, account_id))").execute());
    affected(db.raw("insert into accounts values(3, 1, 12.5), (2, 1, 21.5)").execute());
    check_equal(affected(db.patch<account>(2, 1).set(&account::balance, 42.5).execute()),
                std::uint64_t{1});
    auto rows = db.select<account>().where(orm::field(&account::balance) >= 42).open();
    account row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.tenant, 2);
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("snapshots text and binary data, omits generated columns, and preserves insert-only fields") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table profiles(profile_id integer primary key, display_name text,"
                    "mark blob, created integer, revision integer default 42)").execute());
    const char text[] = {'A', '\0', 'B'};
    profile input{99, tstr_new_len(text, sizeof(text)), {0, 4, 255}, 28, 71};
    check_not_null(input.name);
    auto insert = db.insert(input);
    cmeta_data_value_destroy(&orm::row_data<profile>(), &input);
    check_equal(affected(std::move(insert).execute()), std::uint64_t{1});
    {
      auto rows = db.select<profile>().where_key(1).open();
      profile row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.id, 1);
      check_equal(row.revision, 42);
      check_equal(tstr_len(row.name), sizeof(text));
      check_equal(std::memcmp(row.name, text, sizeof(text)), 0);
      check_equal(row.mark[0], 0);
      check_equal(row.mark[2], 255);
      row.mark[1] = 9;
      row.created = 999;
      row.revision = 1;
      auto update = db.update(row);
      cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
      check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
      check_equal(affected(std::move(update).execute()), std::uint64_t{1});
    }
    auto rows = db.select<profile>().open();
    profile row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.created, 28);
    check_equal(row.revision, 42);
    check_equal(row.mark[1], 9);
    check_equal(tstr_len(row.name), sizeof(text));
    cmeta_data_value_destroy(&orm::row_data<profile>(), &row);
  }

  it("uses all key parts in reflection order and respects transaction rollback") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table accounts(org integer, account_id integer, balance real,"
                    "primary key(org, account_id))").execute());
    for (const auto &item : {account{2, 7, 10.5}, account{3, 7, 21.5}, account{2, 8, 17.5}})
      check_equal(affected(db.insert(item).execute()), std::uint64_t{1});
    auto tx = db.begin();
    check_equal(affected(db.update(account{2, 7, 33.5}).execute(tx)), std::uint64_t{1});
    {
      auto rows = db.select<account>().where_key(2, 7).open(tx);
      account row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.balance, 33.5);
    }
    check_equal(affected(db.remove<account>(2, 8).execute(tx)), std::uint64_t{1});
    tx.rollback();
    check_equal(affected(db.remove<account>(2, 8).execute()), std::uint64_t{1});
    check_equal(affected(db.remove<account>(2, 8).execute()), std::uint64_t{0});
    auto rows = db.select<account>().order_by("tenant", ORM_ORDER_ASCENDING).open();
    account row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.balance, 10.5);
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.balance, 21.5);
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("rejects ambiguous columns, keyless mutations and invalid keys before execution") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    check_equal(status_of([&] { (void)db.select<ambiguous>(); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { (void)db.update(ledger{1}); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)db.remove<ledger>(1); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)db.insert(audit{}); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)db.update(audit{1}); }), ORM_STATUS_INVALID_STATE);
    check_equal(status_of([&] { (void)db.remove<account>(7); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { (void)db.remove<account>(7, 1, 2); }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { (void)db.remove<account>(7, nullptr); }), ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { (void)db.remove<account>(7, "1"); }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] { (void)db.remove<account>(UINT64_MAX, 1); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)db.remove<account>(INT64_MIN, 1); }), ORM_STATUS_OUT_OF_RANGE);
    auto malformed = orm_i64(1);
    malformed.reserved = 1;
    check_equal(status_of([&] { (void)db.remove<account>(malformed, 7); }), ORM_STATUS_ABI_MISMATCH);
    db.close();
  }

  it("preserves a selection after rejected predicates and defers writes until demand") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(person_id integer primary key, points integer)").execute());
    { auto abandoned = db.insert(plugin_row{7, 10}).execute(); }
    check_equal(affected(db.insert(plugin_row{7, 20}).execute()), std::uint64_t{1});
    auto query = db.select<plugin_row>();
    check_equal(status_of([&] { query.where("person_id", ORM_COMPARE_EQUAL, 8); }),
                ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] { query.where_key(nullptr); }), ORM_STATUS_NULL_VALUE);
    auto rows = std::move(query).where_key(7u).open();
    plugin_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.score, 20L);
  }

  it("round trips renamed columns using one shared model across translation units") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    affected(db.raw("create table people(points integer, person_id integer primary key)").execute());
    check_equal(affected(db.insert(plugin_row{7, 19}).execute()), std::uint64_t{1});
    check_equal(affected(db.insert(plugin_row{8, 30}).execute()), std::uint64_t{1});
    check_equal(affected(db.update(plugin_row{7, 21}).execute()), std::uint64_t{1});
    {
      auto rows = db.select<plugin_row>().where("score", ORM_COMPARE_GREATER, 20)
          .order_by("id", ORM_ORDER_ASCENDING).limit(2).offset(0).open();
      plugin_row row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.id, 7);
      check_equal(row.score, 21L);
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.id, 8);
      check_equal(row.score, 30L);
      check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
    }
    check_equal(affected(db.remove<plugin_row>(7).execute()), std::uint64_t{1});
    auto rows = db.select<plugin_row>().where_key(7).open();
    plugin_row row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }
}
