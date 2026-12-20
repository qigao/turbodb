#include <orm_message.hpp>
#include "orm_cpp_plugin_row.hpp"
#include "orm_cpp_scheduler.hpp"
#include <orm_unit_of_work.hpp>
#include <orm_session.hpp>
#include "settings.h"
#define ORM_SQLITE_DECLARE_TABLE ORM_DECLARE_MESSAGE
#define ORM_SQLITE_BIND_TABLE(Type) ORM_BIND_MESSAGE(Type, Settings)
#include "settings.orm.hpp"
#include <cmeta/core_data.h>
#include <tinytest.hpp>

// Projection-only messages have no database table.
ORM_DECLARE_MESSAGE(RatingSummary);
ORM_DECLARE_MESSAGE(ScoreStats);
ORM_DECLARE_MESSAGE(ScoreRange);
ORM_BIND_MESSAGE(RatingSummary, Settings);
ORM_BIND_MESSAGE(ScoreStats, Settings);
ORM_BIND_MESSAGE(ScoreRange, Settings);
static_assert(orm::detail::has_sqlite_schema<Preference> && orm::detail::has_row_data<Preference>);
static_assert(orm::detail::has_row_data<RatingSummary> && !orm::detail::has_model<RatingSummary>);
static_assert(!orm::detail::has_sqlite_schema<RatingSummary>);
using orm::field_state;

struct Rating { int owner; int points; tstr label; };
cmeta_reflect_value(Rating, "orm.test.Rating",
    cmeta_field(int, owner)
    cmeta_field(int, points)
    cmeta_data_field(tstr, label, CMETA_TSTR_DATA_REF, CMETA_TSTR_TYPE_REF)
);
ORM_BIND_ROW(Rating);
template <> inline constexpr auto orm::model<Rating> = orm::table("ratings");

namespace {
template <typename Row, typename = void> constexpr bool can_patch = false;
template <typename Row> constexpr bool can_patch<Row, std::void_t<
    decltype(std::declval<orm::connection &>().patch<Row>(1))>> = true;
static_assert(can_patch<plugin_row> && !can_patch<Preference>);

using test_plugin::schema_database;
using test_plugin::execute;

template <typename Action>
orm_status_t status_of(Action action) {
  try { action(); }
  catch (const orm::status_error &error) { return error.status(); }
  return ORM_STATUS_OK;
}

constexpr unsigned score = 1u << Preference_OPTIONAL_score;
constexpr unsigned revision = 1u << Preference_OPTIONAL_revision;
constexpr unsigned note = 1u << Preference_OPTIONAL_note;
constexpr unsigned null_score = 1u << Preference_NULLABLE_score;
constexpr unsigned null_note = 1u << Preference_NULLABLE_note;

auto rating_summaries(orm::connection &db) {
  return db.from<Preference>().left_join(&Preference::id, &Rating::owner)
      .order_by(&Preference::id, ORM_ORDER_ASCENDING)
      .project(orm::as(&Preference::id, &RatingSummary::userId),
               orm::as(&Rating::points, &RatingSummary::points),
               orm::as(&Preference::weight, &RatingSummary::weight),
               orm::as(&Rating::label, &RatingSummary::label));
}
} // namespace

spec("DataBind MessagePlan model") {
  it("applies the message defaults, null state and validation to synchronous raw queries") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    auto tx = db.begin();
    const auto saved = db.raw("select 1 as id, 3 as weight, null as score, ? as note")
        .bind("kept").one<Preference>(tx);
    tx.rollback();
    check_equal(saved->note, "kept");
    check_equal(saved->revision, 1);
    check_true(orm::field_state_of(*saved, &Preference::score) == field_state::null);
    bool invalid = false;
    try { (void)db.raw("select 2 as id, 21 as weight, 'bad' as note").exists<Preference>(); }
    catch (const orm::flow_error &error) {
      invalid = std::string_view(error.what()).find("weight") != std::string_view::npos;
    }
    check_true(invalid);
  }

  it("round-trips a renamed nullable bool8 alongside an ordinary uint8") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    Toggle row{};
    row.id = 1;
    row.priority = 255;
    row.enabled = 1;
    orm::set_field_state(row, &Toggle::enabled, field_state::value);
    check_equal(db.insert(row).affected(), UINT64_C(1));
    row.id = 2;
    row.priority = 1;
    row.enabled = 0;
    check_equal(db.insert(row).affected(), UINT64_C(1));
    row.id = 3;
    orm::set_field_state(row, &Toggle::enabled, field_state::null);
    check_equal(db.insert(row).affected(), UINT64_C(1));
    const auto enabled = orm::field(&Toggle::enabled);
    const auto priority = orm::field(&Toggle::priority);
    const auto on = db.select<Toggle>().where(enabled == 1 && priority > 2).one();
    const auto off = db.select<Toggle>().where(enabled != 1u).one();
    const auto missing = db.select<Toggle>().where(enabled.is_null()).one();
    check_true(db.select<Toggle>().where(&Toggle::enabled, 1).where(&Toggle::priority, 255).exists());
    check_equal(db.from<Toggle>().where(&Toggle::enabled, 0u).count(), INT64_C(1));
    check_equal(db.from<Toggle>().where(enabled.in({0u, 1u})).count(), INT64_C(2));
    const auto states = orm::count_distinct(&Toggle::enabled);
    const auto range = db.from<Toggle>().having(states == 2)
        .project(orm::as(states, &ScoreRange::labels),
                 orm::as(orm::min(&Toggle::priority), &ScoreRange::lowest),
                 orm::as(orm::max(&Toggle::priority), &ScoreRange::highest)).one();
    check_equal(range->labels, INT64_C(2));
    check_equal(range->lowest, INT64_C(1));
    check_equal(range->highest, INT64_C(255));
    check_equal(db.from<Toggle>().where(enabled.not_in({0}) && priority.between(2, 255)).count(),
                INT64_C(1));
    check_true(orm::field_state_of(*on, &Toggle::enabled) == field_state::value);
    check_equal(on->enabled, 1u);
    check_equal(on->priority, 255u);
    check_true(orm::field_state_of(*off, &Toggle::enabled) == field_state::value);
    check_equal(off->enabled, 0u);
    check_equal(off->priority, 1u);
    check_true(orm::field_state_of(*missing, &Toggle::enabled) == field_state::null);
    orm::session edits(db);
    auto *saved = edits.find<Toggle>(1);
    check_not_null(saved);
    saved->enabled = 0;
    check_equal(edits.commit(), std::size_t{1});
    check_equal(db.from<Toggle>().where(enabled == 0u).count(), INT64_C(2));
    const auto stats = db.from<Toggle>()
        .project(orm::as(orm::count(&Toggle::enabled), &ScoreStats::samples),
                 orm::as(orm::sum(&Toggle::priority), &ScoreStats::total),
                 orm::as(orm::avg(&Toggle::priority), &ScoreStats::mean)).one();
    check_equal(stats->samples, INT64_C(2));
    check_equal(stats->total, INT64_C(257));
    for (int id : {1, 2, 3})
      check_equal(db.remove<Toggle>(id).affected(), UINT64_C(1));
  }

  it("rejects noncanonical bool8 values, ordering comparisons and numeric aggregates") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    const auto enabled = orm::field(&Toggle::enabled);
    check_equal(status_of([&] { (void)(enabled == 2); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)enabled.in({1, 2}); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)enabled.not_in({0, -1}); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)enabled.between(0, 1); }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] { (void)enabled.not_between(0, 1); }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] { (void)db.select<Toggle>().where(&Toggle::enabled, 2); }),
                ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)db.from<Toggle>().where(&Toggle::enabled, 256); }),
                ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)(enabled != -1); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)(enabled == 256u); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)(enabled != UINT64_MAX); }), ORM_STATUS_OUT_OF_RANGE);
    check_equal(status_of([&] { (void)(enabled < 1); }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] { (void)(enabled >= 0); }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] {
      (void)db.from<Toggle>().having(orm::sum(&Toggle::enabled) > 0);
    }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] {
      (void)db.from<Toggle>().having(orm::min(&Toggle::enabled) == 0);
    }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] {
      (void)db.from<Toggle>()
          .project(orm::as(orm::count_distinct(&Toggle::enabled), &ScoreRange::labels),
                   orm::as(orm::min(&Toggle::priority), &ScoreRange::lowest),
                   orm::as(orm::max(&Toggle::enabled), &ScoreRange::highest));
    }), ORM_STATUS_TYPE_ERROR);
    check_equal(status_of([&] {
      (void)db.from<Toggle>()
          .project(orm::as(orm::count(), &ScoreStats::samples),
                   orm::as(orm::sum(&Toggle::priority), &ScoreStats::total),
                   orm::as(orm::avg(&Toggle::enabled), &ScoreStats::mean));
    }), ORM_STATUS_TYPE_ERROR);
    Toggle invalid{};
    invalid.id = 4;
    invalid.enabled = 2;
    orm::set_field_state(invalid, &Toggle::enabled, field_state::value);
    check_equal(status_of([&] { (void)db.insert(invalid); }), ORM_STATUS_OUT_OF_RANGE);
  }

  it("keeps omitted bool8 fields absent and rejects invalid projected values") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    {
      auto rows = db.raw("select 1 as priority, 1 as id").open<Toggle>();
      Toggle row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_true(orm::field_state_of(row, &Toggle::enabled) == field_state::absent);
      Toggle_clear(&row);
    }
    auto rows = db.raw("select 9 as id, 2 as enabled, 1 as priority").open<Toggle>();
    Toggle row{};
    const auto step = rows.next(row);
    check_equal(step.kind, CFLOW_STEP_ERROR);
    check_true(step.error && std::strstr(step.error, "enabled"));
    check_equal(row.id, 0);
    check_true(orm::field_state_of(row, &Toggle::enabled) == field_state::absent);
  }

  it("rewinds a failed insert range and preserves prior session edits, explicit NULL and defaults") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    Preference original{};
    original.id = -301;
    original.weight = 3;
    check_equal(db.insert(original).affected(), UINT64_C(1));
    orm::session edits(db);
    auto *current = edits.find<Preference>(original.id);
    check_not_null(current);
    current->weight = 4;
    Preference input[2]{};
    input[0].id = -302;
    input[0].weight = 5;
    orm::set_field_state(input[0], &Preference::score, field_state::null);
    input[1].id = -303;
    input[1].weight = 21;
    check_equal(status_of([&] { edits.insert_many(input); }), ORM_STATUS_VALIDATION_ERROR);
    check_true(edits.find<Preference>(original.id) == current);
    input[1].weight = 6;
    orm::set_field_state(input[1], &Preference::note, field_state::value);
    input[1].note = tstr_new_len("saved", 5);
    edits.insert_many(input);
    for (auto &row : input) Preference_clear(&row);
    check_equal(edits.size(), std::size_t{1});
    check_equal(edits.commit(), std::size_t{3});
    const auto updated = db.select<Preference>().where_key(-301).one();
    const auto first = db.select<Preference>().where_key(-302).one();
    const auto second = db.select<Preference>().where_key(-303).one();
    check_equal(updated->weight, 4);
    check_true(orm::field_state_of(*first, &Preference::score) == field_state::null);
    check_equal(second->score, 7);
    check_equal(second->note, "saved");
    for (int id : {-301, -302, -303})
      check_equal(db.remove<Preference>(id).affected(), UINT64_C(1));
  }

  it("keeps a null C-string key distinct from an explicitly empty composite key") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table suggestions(owner integer, description text, primary key(owner,description))").execute());
    execute(db.raw("insert into suggestions values(1,''),(1,'other')").execute());
    const char *missing = nullptr;
    char *mutable_missing = nullptr;
    orm::session session(db);
    auto *empty = session.find<Suggestion>(1, vstr{});
    check_not_null(empty);
    check_true(empty == session.find<Suggestion>(1, std::string_view{}));
    const auto removed = status_of([&] { execute(db.remove<Suggestion>(1, missing).execute()); });
    orm::session verify(db);
    check_not_null(verify.find<Suggestion>(1, std::string_view{}));
    check_equal(removed, ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { (void)session.find<Suggestion>(1, missing); }), ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { (void)db.select<Suggestion>().where_key(1, mutable_missing); }),
                ORM_STATUS_NULL_VALUE);
    check_equal(status_of([&] { session.remove<Suggestion>(1, missing); }), ORM_STATUS_NULL_VALUE);
    check_equal(session.commit(), std::size_t{0});
    check_not_null(verify.find<Suggestion>(1, vstr{"other!", 5}));
    const auto description = orm::field(&Suggestion::description);
    check_true(db.select<Suggestion>().where(description.like(VSTR_LIT("oth%")))
        .where_key(1, VSTR_LIT("other")).exists());
  }

  it("only queries missing parents for a composite foreign key and skips NULL components") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table suggestions(owner integer, description text, primary key(owner,description))").execute());
    execute(db.raw("create table recommendations(id integer primary key, owner integer, description text)").execute());
    execute(db.raw("insert into suggestions values(1,'one'),(1,'two')").execute());
    execute(db.raw("insert into recommendations values(1,1,'one'),(2,1,'two'),(3,1,null),(4,1,'one')").execute());
    orm::session session(db);
    auto *known = session.find<Suggestion>(1, "one");
    check_not_null(known);
    auto children = session.load(db.select<Recommendation>().order_by(&Recommendation::id, ORM_ORDER_ASCENDING));
    execute(db.raw("delete from suggestions where description='one'").execute());
    auto via_suggestion = orm::via(&Recommendation::owner, &Recommendation::description);
    via_suggestion.batch_size = 1;
    auto mixed = session.belongs_to<Suggestion>(children, via_suggestion);
    check_equal(mixed.query_count(), std::size_t{1});
    check_equal(mixed.row_count(), std::size_t{2});
    check_true(mixed[0] == known);
    check_true(mixed[1] == session.find<Suggestion>(1u, std::string("two")));
    check_null(mixed[2]);
    check_true(mixed[3] == known);
    auto cached = session.belongs_to<Suggestion>(children);
    check_equal(cached.query_count(), std::size_t{0});
    check_equal(cached.row_count(), std::size_t{2});
    check_true(cached[1] == mixed[1]);
    check_equal(session.commit(), std::size_t{0});
  }

  it("charges composite-key parameters only for parents that are missing from the session") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database().max_parameters(1));
    execute(db.raw("create table suggestions(owner integer, description text, primary key(owner,description))").execute());
    execute(db.raw("create table recommendations(id integer primary key, owner integer, description text)").execute());
    execute(db.raw("insert into suggestions values(7,'a'),(7,'b')").execute());
    execute(db.raw("insert into recommendations values(1,7,'a'),(2,7,null),(3,7,'b')").execute());
    orm::session edits(db);
    const auto links = edits.load(db.select<Recommendation>().order_by(&Recommendation::id, ORM_ORDER_ASCENDING));
    const auto known = edits.load(db.select<Suggestion>().where(orm::field(&Suggestion::description) == "a"));
    const auto cached = edits.belongs_to<Suggestion>(std::array{links.at(0), links.at(1), links.at(0)});
    check_equal(cached.query_count(), std::size_t{0});
    check_equal(cached.row_count(), std::size_t{1});
    check_true(cached[0] == known.at(0) && cached[2] == cached[0]);
    check_null(cached[1]);
    check_equal(status_of([&] { (void)edits.belongs_to<Suggestion>(links); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(edits.size(), std::size_t{4});
    const auto all = edits.load(db.select<Suggestion>());
    check_equal(all.size(), std::size_t{2});
    const auto resolved = edits.belongs_to<Suggestion>(links);
    check_equal(resolved.query_count(), std::size_t{0});
    check_equal(resolved.row_count(), std::size_t{2});
    check_true(resolved[0] == cached[0]);
    check_equal(resolved[2]->description, "b");
    check_equal(edits.commit(), std::size_t{0});
  }

  it("keeps MessagePlan state and edits on the same session entity through relationship reads") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table preferences(user_id integer primary key, score integer, revision integer,"
                   " weight integer, note text)").execute());
    execute(db.raw("create table recommendations(id integer primary key, owner integer, description text)").execute());
    execute(db.raw("insert into preferences values(1,null,2,10,'owner')").execute());
    execute(db.raw("insert into recommendations values(1,1,'first'),(2,null,'other'),(3,1,'last')").execute());
    orm::session session(db);
    auto rows = session.load(db.select<Recommendation>().order_by(&Recommendation::id, ORM_ORDER_ASCENDING));
    auto parents = session.belongs_to<Preference>(rows);
    check_equal(parents.query_count(), std::size_t{1});
    check_null(parents[1]);
    check_true(parents[0] == parents[2]);
    auto *person = session.find<Preference>(1);
    check_true(person == parents[0]);
    check_true(orm::field_state_of(*person, &Preference::score) == field_state::null);
    person->note[0] = 'O';
    person->score = 12;
    orm::set_field_state(*person, &Preference::score, field_state::value);
    auto refreshed = session.load(db.select<Preference>());
    check_true(refreshed.at(0) == person);
    check_equal(refreshed.at(0)->note, "Owner");
    auto children = session.has_many<Recommendation>(refreshed);
    check_equal(children[0].size(), std::size_t{2});
    check_equal(session.size(), std::size_t{4});
    check_equal(session.commit(), std::size_t{1});
    orm::session verify(db);
    auto *saved = verify.find<Preference>(1);
    check_equal(saved->note, "Owner");
    check_equal(saved->score, 12);
    db.close();
    check_equal(rows[2]->description, "last");
  }

  it("discards a partial MessagePlan read and validates local edits before committing") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table preferences(user_id integer primary key, score integer, revision integer,"
                   " weight integer, note text)").execute());
    execute(db.raw("insert into preferences values(1,1,1,10,'valid'),(2,2,1,21,'invalid')").execute());
    orm::session session(db);
    bool failed = false;
    try { (void)session.load(db.select<Preference>().order_by(&Preference::id, ORM_ORDER_ASCENDING)); }
    catch (const orm::flow_error &) { failed = true; }
    check_true(failed);
    check_equal(session.size(), std::size_t{0});
    auto *row = session.find<Preference>(1);
    row->weight = 21;
    check_equal(status_of([&] { session.commit(); }), ORM_STATUS_VALIDATION_ERROR);
    orm::session verify(db);
    check_equal(verify.find<Preference>(1)->weight, 10);
    check_equal(row->note, "valid");
  }

  it("detects a peer replacing an original NULL with the declared default") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    auto peer = owner.connect(schema_database());
    Preference initial{};
    initial.id = -104;
    initial.weight = 10;
    orm::set_field_state(initial, &Preference::score, field_state::null);
    execute(db.insert(initial).execute());

    orm::session edits(db), concurrent(peer);
    auto *local = edits.find<Preference>(-104);
    auto *remote = concurrent.find<Preference>(-104);
    check_not_null(local);
    check_not_null(remote);
    check_true(orm::field_state_of(*local, &Preference::score) == field_state::null);
    remote->score = 7;
    orm::set_field_state(*remote, &Preference::score, field_state::value);
    check_equal(concurrent.commit(), std::size_t{1});
    local->score = 9;
    local->weight = 11;
    orm::set_field_state(*local, &Preference::score, field_state::value);
    check_equal(status_of([&] { edits.commit(); }), ORM_STATUS_CONSTRAINT);

    orm::session verify(db);
    auto *stored = verify.find<Preference>(-104);
    check_not_null(stored);
    check_true(orm::field_state_of(*stored, &Preference::score) == field_state::value);
    check_equal(stored->score, 7);
    check_equal(stored->weight, 10);
    execute(db.remove<Preference>(-104).execute());
  }

  it("tracks SQL NULL transitions and preserves untouched and absent columns") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table preferences(user_id integer primary key, score integer, revision integer,"
                   " weight integer, note text)").execute());
    execute(db.raw("insert into preferences values(5,null,4,10,'memo')").execute());
    Preference row{};
    row.id = 5;
    row.weight = 10;
    row.note = tstr_new_len("memo", 4);
    orm::set_field_state(row, &Preference::score, field_state::null);
    orm::set_field_state(row, &Preference::note, field_state::value);
    orm::unit_of_work work(db);
    work.track(row);
    row.score = 9;
    orm::set_field_state(row, &Preference::score, field_state::value);
    orm::set_field_state(row, &Preference::note, field_state::null);
    execute(db.raw("update preferences set weight=15 where user_id=5").execute());
    check_equal(work.commit(), std::size_t{1});
    Preference_clear(&row);
    auto rows = db.select<Preference>().where_key(5).open();
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.weight, 15);
    check_equal(row.score, 9);
    check_equal(row.revision, 4);
    check_true(orm::field_state_of(row, &Preference::note) == field_state::null);
    Preference_clear(&row);
  }

  it("validates complete tracked messages before writing and rejects unknown originals") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    Preference row{};
    row.id = 4;
    row.weight = 21;
    orm::unit_of_work invalid(db);
    check_equal(status_of([&] { invalid.track(row); }), ORM_STATUS_VALIDATION_ERROR);
    row.weight = 5;
    invalid.insert(row);
    invalid.track(row);
    row.weight = 21;
    // There is no preferences table. A command dispatched first would fail in SQLite.
    check_equal(status_of([&] { invalid.commit(); }), ORM_STATUS_VALIDATION_ERROR);
    row.weight = 5;
    orm::unit_of_work missing(db);
    missing.track(row);
    orm::set_field_state(row, &Preference::score, field_state::null);
    check_equal(status_of([&] { missing.commit(); }), ORM_STATUS_INVALID_ARGUMENT);
    orm::unit_of_work omitted(db);
    omitted.track(row);
    orm::set_field_state(row, &Preference::score, field_state::absent);
    check_equal(status_of([&] { omitted.commit(); }), ORM_STATUS_INVALID_ARGUMENT);
    Preference_clear(&row);
  }

  it("checks transaction and connection state without issuing SQL for all-NULL association keys") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    Recommendation items[1]{};
    orm::set_field_state(items[0], &Recommendation::owner, field_state::null);
    orm::set_field_state(items[0], &Recommendation::description, field_state::null);
    {
      auto tx = db.begin();
      const auto missing = orm::belongs_to<Suggestion>(db, tx, items);
      check_equal(missing.query_count(), std::size_t{0});
      check_null(missing[0]);
      check_equal(orm_transaction_commit(tx.native_handle(), nullptr), ORM_STATUS_OK);
      check_equal(status_of([&] { (void)orm::belongs_to<Suggestion>(db, tx, items); }),
                  ORM_STATUS_INVALID_STATE);
    }
    check_equal(orm_connection_close(db.native_handle(), nullptr), ORM_STATUS_OK);
    check_equal(status_of([&] { (void)orm::belongs_to<Suggestion>(db, items); }),
                ORM_STATUS_INVALID_STATE);
    Recommendation_clear(&items[0]);
  }

  it("checks every component of a nullable composite key before skipping the lookup") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    check_true(orm::sqlite_schema_diff<Suggestion>(db).empty());
    check_true(orm::sqlite_schema_diff<Recommendation>(db).empty());
    Recommendation children[1]{};
    orm::set_field_state(children[0], &Recommendation::owner, field_state::null);
    check_equal(status_of([&] { (void)orm::belongs_to<Suggestion>(db, children); }),
                ORM_STATUS_INVALID_ARGUMENT);
    orm::set_field_state(children[0], &Recommendation::description, field_state::null);
    auto parents = orm::belongs_to<Suggestion>(db, children);
    check_equal(parents.query_count(), std::size_t{0});
    check_null(parents[0]);
    Recommendation_clear(&children[0]);
  }

  it("discards earlier batches on a validated parent read failure and releases the cursor") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table preferences(user_id integer, score integer, revision integer,"
                   " weight integer, note text)").execute());
    execute(db.raw("create table recommendations(id integer, owner integer, description text)").execute());
    execute(db.raw("insert into preferences values(1,7,1,3,'retained'),(2,7,1,21,'invalid')").execute());
    execute(db.raw("insert into recommendations values(1,1,'one'),(2,2,'two')").execute());
    bool failed = false;
    try { (void)orm::belongs_to<Preference>(db, db.select<Recommendation>(), {"preference", 1}); }
    catch (const orm::flow_error &) { failed = true; }
    check_true(failed);
    execute(db.raw("update preferences set weight=4 where user_id=2").execute());
    auto related = orm::belongs_to<Preference>(db, db.select<Recommendation>(), {"preference", 1});
    check_equal(related.query_count(), std::size_t{3});
    check_equal(related.row_count(), std::size_t{2});
  }

  it("distinguishes absent and NULL relation keys and retains validated MessagePlan buffers") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table preferences(user_id integer, score integer, revision integer,"
                   " weight integer, note text)").execute());
    execute(db.raw("create table recommendations(id integer, owner integer, description text)").execute());
    execute(db.raw("insert into preferences values(1,null,2,10,'owner')").execute());
    execute(db.raw("insert into recommendations values(5,1,'first'),(8,null,'unrelated')").execute());
    Recommendation children[2]{};
    check_equal(status_of([&] { (void)orm::belongs_to<Preference>(db, children); }),
                ORM_STATUS_INVALID_ARGUMENT);
    for (auto &child : children)
      orm::set_field_state(child, &Recommendation::owner, field_state::null);
    auto missing = orm::belongs_to<Preference>(db, children);
    check_equal(missing.query_count(), std::size_t{0});
    check_null(missing[0]);
    children[1].owner = 1;
    orm::set_field_state(children[1], &Recommendation::owner, field_state::value);
    auto parents = orm::belongs_to<Preference>(db, children);
    check_equal(parents.query_count(), std::size_t{1});
    check_null(parents[0]);
    check_equal(parents[1]->note, "owner");
    check_true(orm::field_state_of(*parents[1], &Preference::score) == field_state::null);
    Preference input[1]{};
    input[0].id = 1;
    auto matches = orm::has_many<Recommendation>(db, input);
    auto joined = orm::belongs_to<Preference>(db, db.select<Recommendation>()
        .order_by(&Recommendation::id, ORM_ORDER_ASCENDING));
    auto retained = std::move(joined);
    db.close();
    check_equal(matches.row_count(), std::size_t{1});
    check_equal(matches[0].at(0)->description, "first");
    check_true(orm::field_state_of(*matches[0].at(0), &Recommendation::description) == field_state::value);
    check_equal(retained.query_count(), std::size_t{2});
    check_equal(retained.source(0).description, "first");
    check_equal(retained.source(1).description, "unrelated");
    check_true(orm::field_state_of(retained.source(1), &Recommendation::owner) == field_state::null);
    check_equal(retained[0]->note, "owner");
    check_null(retained[1]);
    for (auto &child : children) Recommendation_clear(&child);
    Preference_clear(&input[0]);
  }

  it("decodes distinct counts and nullable extrema across empty, all-NULL and mixed inputs") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table ratings(owner integer, points integer, label text)").execute());
    execute(db.raw("insert into ratings values(1,NULL,NULL),(2,-7,'a'),(2,0,'a'),"
                   "(2,11,NULL),(2,NULL,''),(3,42,'b')").execute());
    const auto labels = orm::count_distinct(&Rating::label);
    const auto low = orm::min(&Rating::points);
    const auto high = orm::max(&Rating::points);
    const auto project_range = [&](auto source) {
      return std::move(source).project(orm::as(high, &ScoreRange::highest),
                                       orm::as(labels, &ScoreRange::labels),
                                       orm::as(low, &ScoreRange::lowest));
    };
    const auto range = [&](int id) {
      return project_range(db.from<Rating>().where(&Rating::owner, id)).one();
    };
    const auto reference = [&](int id) {
      return db.raw("select count(distinct label) as labels, min(points) as lowest, "
                    "max(points) as highest from ratings where owner = ?")
          .bind(id).one<ScoreRange>();
    };
    for (int id : {0, 1}) {
      const auto row = range(id);
      const auto raw = reference(id);
      check_equal(row->labels, INT64_C(0));
      check_equal(raw->labels, row->labels);
      check_true(orm::field_state_of(*raw, &ScoreRange::lowest) == field_state::null);
      check_true(orm::field_state_of(*raw, &ScoreRange::highest) == field_state::null);
      check_true(orm::field_state_of(*row, &ScoreRange::lowest) == field_state::null);
      check_true(orm::field_state_of(*row, &ScoreRange::highest) == field_state::null);
    }
    const auto row = range(2);
    check_equal(row->labels, INT64_C(2));
    check_true(orm::field_state_of(*row, &ScoreRange::lowest) == field_state::value);
    check_true(orm::field_state_of(*row, &ScoreRange::highest) == field_state::value);
    check_equal(row->lowest, INT64_C(-7));
    check_equal(row->highest, INT64_C(11));
    const auto raw = reference(2);
    check_equal(raw->labels, row->labels);
    check_equal(raw->lowest, row->lowest);
    check_equal(raw->highest, row->highest);
    // SELECT DISTINCT deduplicates output tuples after the aggregates run.
    const auto summary = db.from<Rating>().where(&Rating::owner, 2).distinct()
        .project(orm::as(orm::count(&Rating::label), &ScoreStats::samples),
                 orm::as(orm::sum(&Rating::points), &ScoreStats::total),
                 orm::as(orm::avg(&Rating::points), &ScoreStats::mean)).one();
    check_equal(summary->samples, INT64_C(3));
    const auto grouped = db.raw(
        "select count(distinct label) as labels, min(points) as lowest, max(points) as highest "
        "from ratings where owner >= ? group by owner "
        "having count(distinct label) >= ? and min(points) < ? and max(points) <= ?")
        .bind(1).bind(2).bind(0).bind(11).one<ScoreRange>();
    check_equal(grouped->labels, row->labels);
    check_equal(grouped->lowest, row->lowest);
    check_equal(grouped->highest, row->highest);
    auto tx = db.begin();
    const auto matched = project_range(db.from<Rating>()
        .having(labels >= 2).having(low < 0).having(high <= 11)
        .where(orm::field(&Rating::owner) >= 1).group_by(&Rating::owner)).one(tx);
    check_equal(matched->labels, grouped->labels);
    check_equal(matched->lowest, grouped->lowest);
    check_equal(matched->highest, grouped->highest);
    check_false(project_range(db.from<Rating>().group_by(&Rating::owner)
        .having(labels > 2)).exists(tx));
    tx.rollback();
  }

  it("preserves aggregate NULLs, fractional means and sums wider than a source member") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table ratings(owner integer, points integer)").execute());
    auto stats = [&] {
      return db.from<Rating>()
          .project(orm::as(orm::count(&Rating::points), &ScoreStats::samples),
                   orm::as(orm::sum(&Rating::points), &ScoreStats::total),
                   orm::as(orm::avg(&Rating::points), &ScoreStats::mean)).open();
    };
    ScoreStats row{};
    {
      auto rows = stats();
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.samples, INT64_C(0));
      check_true(orm::field_state_of(row, &ScoreStats::total) == field_state::null);
      check_true(orm::field_state_of(row, &ScoreStats::mean) == field_state::null);
      ScoreStats_clear(&row);
    }
    execute(db.raw("insert into ratings values(1,2147483647),(2,2),(3,NULL)").execute());
    {
      auto rows = stats();
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.samples, INT64_C(2));
      check_true(orm::field_state_of(row, &ScoreStats::total) == field_state::value);
      check_equal(row.total, INT64_C(2147483649));
      check_true(row.mean == 1073741824.5);
      ScoreStats_clear(&row);
    }
  }

  it("owns projected MessagePlan text and NULL state after an early transactional read") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table preferences(user_id integer, weight integer)").execute());
    execute(db.raw("create table ratings(owner integer, points integer, label text)").execute());
    check_false(rating_summaries(db).exists());
    auto tx = db.begin();
    execute(db.raw("insert into preferences values(1,5),(2,6)").execute(tx));
    execute(db.raw("insert into ratings values(1,0,'matched')").execute(tx));
    check_true(rating_summaries(db).exists(tx));
    const auto first = rating_summaries(db).first(tx);
    check_equal(status_of([&] { (void)rating_summaries(db).one(tx); }), ORM_STATUS_CONSTRAINT);
    execute(db.raw("delete from preferences where user_id=1").execute(tx));
    auto only = rating_summaries(db).one(tx);
    const auto moved = std::move(only);
    tx.rollback();
    check_false(static_cast<bool>(rating_summaries(db).first()));
    check_equal(first->userId, 1);
    check_equal(first->label, "matched");
    check_true(orm::field_state_of(*first, &RatingSummary::points) == field_state::value);
    check_equal(moved->userId, 2);
    check_true(orm::field_state_of(*moved, &RatingSummary::points) == field_state::null);
    check_true(orm::field_state_of(*moved, &RatingSummary::label) == field_state::null);
  }

  it("projects LEFT JOIN misses as explicit NULL and validates canonical result fields") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table preferences(user_id integer, weight integer)").execute());
    execute(db.raw("create table ratings(owner integer, points integer, label text)").execute());
    execute(db.raw("insert into preferences values(1,5),(2,6),(3,21)").execute());
    execute(db.raw("insert into ratings values(1,0,'matched')").execute());
    auto rows = rating_summaries(db).open();
    RatingSummary row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.userId, 1);
    check_equal(row.points, 0);
    check_true(orm::field_state_of(row, &RatingSummary::points) == field_state::value);
    check_equal(row.label, "matched");
    RatingSummary_clear(&row);
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.userId, 2);
    check_equal(row.weight, 6);
    check_true(orm::field_state_of(row, &RatingSummary::points) == field_state::null);
    check_true(orm::field_state_of(row, &RatingSummary::label) == field_state::null);
    orm::set_field_state(row, &RatingSummary::points, field_state::absent);
    check_true(orm::field_state_of(row, &RatingSummary::points) == field_state::absent);
    RatingSummary_clear(&row);
    check_equal(rows.next(row).kind, CFLOW_STEP_ERROR);
    check_equal(row.userId, 0);
  }

  it("retains projected text and NULL flags after async subscription close") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(test_plugin::memory_database());
    execute(db.raw("create table preferences(user_id integer, weight integer)").execute());
    execute(db.raw("create table ratings(owner integer, points integer, label text)").execute());
    execute(db.raw("insert into preferences values(5,10)").execute());
    execute(db.raw("insert into ratings values(5,NULL,'owned')").execute());
    test_plugin::flow_scheduler scheduler;
    orm_async_config_t async{sizeof(async), &scheduler.native, 1u, 10000u};
    RatingSummary retained{};
    cflow_subscriber_callbacks callbacks{
        [](void *user, const cmeta_type_desc *type, const void *value) {
          return type->traits->copy_construct(user, value);
        }, [](void *, const char *) {}, [](void *) {}, &retained};
    auto sink = cflow_subscriber_from_callbacks(&callbacks);
    auto run = rating_summaries(db).open_async(async).pipe().take(1u).subscribe(scheduler.native, sink);
    check_equal(run.request(1u).status, CFLOW_STATUS_OK);
    test_plugin::pump_until(scheduler.native, [&] { return run.done(); });
    check_true(run.done());
    check_null(run.error());
    run.close();
    check_equal(retained.userId, 5);
    check_equal(retained.label, "owned");
    check_true(orm::field_state_of(retained, &RatingSummary::points) == field_state::null);
    RatingSummary_clear(&retained);
  }

  it("validates before writing and resolves physical names during validated reads") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    check_true(orm::sqlite_schema_diff<Preference>(db).empty());
    Preference input{};
    input.id = 1;
    check_equal(status_of([&] { (void)db.insert(input); }), ORM_STATUS_VALIDATION_ERROR);
    input.weight = 3;
    orm::set_field_state(input, &Preference::note, field_state::null);
    input.score = 99;
    execute(db.insert(input).execute());
    input.weight = 21;
    check_equal(status_of([&] { (void)db.update(input); }), ORM_STATUS_VALIDATION_ERROR);
    auto rows = db.select<Preference>().where_key(1).open();
    Preference row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.id, 1);
    check_equal(row.weight, 3);
    check_equal(row.score, 7);
    check_equal(row.revision, 1);
    check_equal(unsigned(row._presence[0]), score | note | revision);
    check_equal(unsigned(row._nulls[0]), null_note);
    Preference_clear(&row);
  }

  it("omits absent assignments and preserves explicit SQL NULL in a transaction") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    auto tx = db.begin();
    Preference input{};
    input.id = 2;
    input.weight = 10;
    orm::set_field_state(input, &Preference::note, field_state::value);
    input.note = tstr_new_len("keep", 4u);
    auto command = db.insert(input);
    Preference_clear(&input);
    execute(std::move(command).execute(tx));
    input.id = 2;
    input.weight = 12;
    orm::set_field_state(input, &Preference::score, field_state::null);
    execute(db.update(input).execute(tx));
    const auto saved = db.select<Preference>().where_key(2).one(tx);
    {
      auto rows = db.select<Preference>().where(orm::field(&Preference::score).is_null())
          .where_key(2).open(tx);
      Preference row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.weight, 12);
      check_equal(unsigned(row._presence[0]), score | note | revision);
      check_equal(unsigned(row._nulls[0]), null_score);
      check_equal(row.note, "keep");
      Preference_clear(&row);
    }
    tx.rollback();
    check_equal(saved->note, "keep");
    check_true(orm::field_state_of(*saved, &Preference::score) == field_state::null);
    auto rows = db.select<Preference>().where_key(2).open();
    Preference row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
  }

  it("uses logical defaults only for absent fields and rejects contradictory state") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    auto rows = db.raw("select 8 as id, 3 as weight").open<Preference>();
    Preference row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.score, 7);
    check_true(orm::field_state_of(row, &Preference::score) == field_state::value);
    check_true(orm::field_state_of(row, &Preference::note) == field_state::absent);
    check_equal(row.revision, 1);
    check_equal(status_of([&] {
      orm::set_field_state(row, &Preference::revision, field_state::null);
    }), ORM_STATUS_INVALID_ARGUMENT);
    orm::set_field_state(row, &Preference::score, field_state::null);
    check_true(orm::field_state_of(row, &Preference::score) == field_state::null);
    orm::set_field_state(row, &Preference::score, field_state::absent);
    check_equal(unsigned(row._nulls[0]), 0u);
    check_equal(status_of([&] {
      orm::set_field_state(row, &Preference::weight, field_state::absent);
    }), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(status_of([&] {
      orm::set_field_state(row, &Preference::id, field_state::null);
    }), ORM_STATUS_INVALID_ARGUMENT);
    row._nulls[0] = null_score;
    check_equal(status_of([&] { (void)db.insert(row); }), ORM_STATUS_TYPE_ERROR);
    Preference_clear(&row);
  }

  it("rolls back owned fields on a validation failure and never publishes the invalid row") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    execute(db.raw("insert into preferences(user_id,weight,note) values(17,0,'bad')").execute());
    {
      auto rows = db.select<Preference>().where_key(17).open();
      Preference row{};
      const auto step = rows.next(row);
      check_equal(step.kind, CFLOW_STEP_ERROR);
      check_true(step.error && std::strstr(step.error, "weight"));
      check_equal(row.id, 0);
      check_equal(unsigned(row._presence[0]), 0u);
      check_equal(rows.next(row).kind, CFLOW_STEP_ERROR);
    }
    auto rows = db.raw("select 'allocated' as note, 4 as id, 21 as weight").open<Preference>();
    Preference row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_ERROR);
    check_null(row.note);
    check_equal(unsigned(row._presence[0]), 0u);
  }

  it("distinguishes zero from NULL and never substitutes a default on a null token") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    Preference input{};
    input.id = 31;
    input.weight = 1;
    orm::set_field_state(input, &Preference::score, field_state::value);
    execute(db.insert(input).execute());
    {
      auto rows = db.select<Preference>().where_key(31).open();
      Preference row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.score, 0);
      check_true(orm::field_state_of(row, &Preference::score) == field_state::value);
      Preference_clear(&row);
    }
    auto rows = db.raw("select 2 as id, 3 as weight, null as revision").open<Preference>();
    Preference row{};
    check_equal(rows.next(row).kind, CFLOW_STEP_ERROR);
    check_equal(row.revision, 0);
  }

  it("preserves NULL and owned values through asynchronous subscription, copy and move") {
    auto owner = test_plugin::sqlite_runtime();
    auto db = owner.connect(schema_database());
    execute(db.raw("insert into preferences(user_id,weight,score,note) "
                   "values (23,5,null,'retained')").execute());
    test_plugin::flow_scheduler scheduler;
    orm_async_config_t async{sizeof(async), &scheduler.native, 1u, 10000u};
    Preference retained{};
    cflow_subscriber_callbacks callbacks{
        [](void *user, const cmeta_type_desc *type, const void *value) {
          return type->traits->copy_construct(user, value);
        }, [](void *, const char *) {}, [](void *) {}, &retained};
    auto sink = cflow_subscriber_from_callbacks(&callbacks);
    auto rows = db.select<Preference>().where_key(23).open_async(async);
    const auto *type = cflow_publisher_output_type(rows.native_handle());
    auto run = std::move(rows).pipe().take(1u).subscribe(scheduler.native, sink);
    check_equal(run.request(1u).status, CFLOW_STATUS_OK);
    test_plugin::pump_until(scheduler.native, [&] { return run.done(); });
    check_true(run.done());
    run.close();
    check_equal(retained.id, 23);
    check_true(orm::field_state_of(retained, &Preference::score) == field_state::null);
    Preference moved{};
    type->traits->move_construct(&moved, &retained);
    check_null(retained.note);
    check_equal(unsigned(retained._presence[0]), 0u);
    check_equal(moved.note, "retained");
    check_true(orm::field_state_of(moved, &Preference::note) == field_state::value);
    check_true(orm::field_state_of(moved, &Preference::score) == field_state::null);
    type->traits->destroy(&moved);
    check_null(moved.note);
    check_equal(unsigned(moved._nulls[0]), 0u);
  }
}
