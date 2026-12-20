#include <orm_session.hpp>
#include "orm_cpp_plugin_row.hpp"
#include "orm_cpp_accounts.hpp"
#include <orm_unit_of_work.hpp>
#include <cmeta/core_data.h>
#include <tinytest.hpp>

#include <algorithm>
#include <initializer_list>
#include <limits>
#include <vector>

static_assert(orm::detail::has_sqlite_schema<Entry> && orm::detail::has_row_data<Entry>);

struct EntrySummary { int accountId; int sequence; int score; tstr title; };
cmeta_reflect_value(EntrySummary, "orm.test.EntrySummary",
    cmeta_field(int, accountId)
    cmeta_field(int, sequence)
    cmeta_field(int, score)
    cmeta_data_field(tstr, title, CMETA_TSTR_DATA_REF, CMETA_TSTR_TYPE_REF)
);
ORM_BIND_ROW(EntrySummary);
struct Points { int total; };
cmeta_reflect_value(Points, "orm.test.Points", cmeta_field(int, total));
ORM_BIND_ROW(Points);
struct AccountScore { int account; int score; };
cmeta_reflect_value(AccountScore, "orm.test.AccountScore", cmeta_field(int, account) cmeta_field(int, score));
ORM_BIND_ROW(AccountScore);

struct Totals { int account; int64_t rows; int64_t matched; int64_t total; double mean; };
cmeta_reflect_value(Totals, "orm.test.Totals",
    cmeta_field(int, account)
    cmeta_data_field(int64_t, rows, &cmeta_data_int64, &cmeta_type_int64)
    cmeta_data_field(int64_t, matched, &cmeta_data_int64, &cmeta_type_int64)
    cmeta_data_field(int64_t, total, &cmeta_data_int64, &cmeta_type_int64)
    cmeta_field(double, mean)
);
ORM_BIND_ROW(Totals);
struct RowCount { int64_t n; };
cmeta_reflect_value(RowCount, "orm.test.RowCount",
    cmeta_data_field(int64_t, n, &cmeta_data_int64, &cmeta_type_int64)
);
ORM_BIND_ROW(RowCount);
struct Metric { int64_t units; double cost; };
cmeta_reflect_value(Metric, "orm.test.Metric",
    cmeta_data_field(int64_t, units, &cmeta_data_int64, &cmeta_type_int64)
    cmeta_field(double, cost)
);
ORM_BIND_ROW(Metric);
template <> inline constexpr auto orm::model<Metric> = orm::table("metrics");

template <typename A, typename B, typename = void> constexpr bool can_project = false;
template <typename A, typename B> constexpr bool can_project<A, B, std::void_t<
    decltype(orm::as(std::declval<A>(), std::declval<B>()))>> = true;
static_assert(can_project<decltype(&Attachment::label), decltype(&EntrySummary::title)>);
static_assert(!can_project<decltype(&Account::score), decltype(&EntrySummary::title)>);
static_assert(!can_project<decltype(orm::count()), decltype(&Points::total)>);
static_assert(can_project<decltype(orm::avg(&Entry::sequence)), decltype(&Totals::mean)>);
static_assert(can_project<decltype(orm::min(&Entry::sequence)), decltype(&Totals::total)>);
static_assert(!can_project<decltype(orm::max(&Entry::sequence)), decltype(&Points::total)>);
static_assert(can_project<decltype(orm::max(&Metric::cost)), decltype(&Totals::mean)>);
static_assert(!can_project<decltype(orm::min(&Metric::cost)), decltype(&Totals::total)>);
static_assert(can_project<decltype(orm::count_distinct(&Attachment::label)), decltype(&Totals::rows)>);
static_assert(!can_project<decltype(orm::count_distinct(&Entry::sequence)), decltype(&Totals::mean)>);

template <typename Query, typename Filter, typename = void> constexpr bool can_filter = false;
template <typename Query, typename Filter>
constexpr bool can_filter<Query, Filter, std::void_t<decltype(
    std::declval<Query &>().where(std::declval<const Filter &>()))>> = true;
using entry_filter = decltype((orm::field(&Entry::sequence) > 0) ||
    ((orm::field(&Account::score) == 7) && orm::field(&Attachment::label).is_null()));
static_assert(can_filter<orm::relation<Entry, Account, Attachment>, entry_filter>);
static_assert(!can_filter<orm::relation<Entry, Account>, entry_filter>);
static_assert(!can_filter<orm::relation<Entry, Attachment>, entry_filter>);
static_assert(!can_filter<orm::selection<Entry>, entry_filter>);
using set_filter = decltype(orm::field(&Entry::sequence).in({1, 2}) &&
                           orm::field(&Account::score).not_between(3, 4));
static_assert(can_filter<orm::relation<Entry, Account>, set_filter>);
static_assert(!can_filter<orm::relation<Entry>, set_filter>);
static_assert(!can_filter<orm::selection<Entry>, set_filter>);
template <typename Query, typename Member, typename = void> constexpr bool can_filter_value = false;
template <typename Query, typename Member>
constexpr bool can_filter_value<Query, Member, std::void_t<decltype(
    std::declval<Query &>().where(std::declval<Member>(), 1))>> = true;
template <typename Query, typename Member, typename = void> constexpr bool can_order_by = false;
template <typename Query, typename Member>
constexpr bool can_order_by<Query, Member, std::void_t<decltype(
    std::declval<Query &>().order_by(std::declval<Member>())), decltype(
    std::declval<Query &>().then_by(std::declval<Member>()))>> = true;
static_assert(can_filter_value<orm::relation<Entry, Account>, decltype(&Account::score)>);
static_assert(can_order_by<orm::relation<Entry, Account>, decltype(&Account::score)>);
static_assert(!can_filter_value<orm::relation<Entry>, decltype(&Account::score)>);
static_assert(!can_order_by<orm::relation<Entry>, decltype(&Account::score)>);
static_assert(!can_filter_value<orm::relation<Entry, Account>, const char *>);
static_assert(!can_order_by<orm::relation<Entry, Account>, const char *>);
template <typename A, typename B, typename = void> constexpr bool can_select_key = false;
template <typename A, typename B> constexpr bool can_select_key<A, B, std::void_t<decltype(
    orm::via(std::declval<A>(), std::declval<B>()))>> = true;
static_assert(can_select_key<decltype(&Receipt::owner), decltype(&Receipt::number)>);
static_assert(!can_select_key<decltype(&Receipt::owner), decltype(&Entry::sequence)>);
template <typename Selector, typename = void> constexpr bool can_load_entries = false;
template <typename Selector> constexpr bool can_load_entries<Selector, std::void_t<decltype(
    orm::has_many<Entry>(std::declval<orm::connection &>(), std::declval<const std::vector<Account> &>(),
                         std::declval<Selector>()))>> = true;
static_assert(can_load_entries<decltype(orm::via(&Entry::account))>);
static_assert(!can_load_entries<decltype(orm::via(&Transfer::sender))>);

using test_plugin::sqlite_runtime;
using test_plugin::memory_database;
using orm::schema_issue;

namespace {
template <typename F> orm_status_t association_status(F action) {
  try { action(); }
  catch (const orm::status_error &error) { return error.status(); }
  return ORM_STATUS_OK;
}

using test_plugin::schema_database;
using test_plugin::execute;

bool rejected(orm::publisher<orm_command_result_t> command, std::string_view reason) {
  orm_command_result_t result = ORM_COMMAND_RESULT_INIT;
  const auto step = command.next(result);
  return step.kind == CFLOW_STEP_ERROR && step.error &&
         std::string_view(step.error).find(reason) != std::string_view::npos;
}

bool contains(const std::vector<orm::schema_difference> &diff,
              schema_issue issue, std::string_view name) {
  return std::any_of(diff.begin(), diff.end(), [&](const auto &item) {
    return item.issue == issue && item.object_name() == name;
  });
}
} // namespace

spec("SaltsUtils compiled SQLite schema") {
  it("applies guarded arithmetic to the current value after a peer writes") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    auto peer = owner.connect(schema_database());
    constexpr int id = -401;
    execute(db.raw("insert into accounts(account_id,tenant,code,points) values(-401,401,1,10)").execute());
    const auto current = [&] {
      const auto row = db.select<Account>().where_key(id).one();
      return row->score;
    };
    const auto debit = [&](int amount) {
      return db.patch<Account>(id).where(&Account::score, orm::compare::ge, amount)
          .decrement(&Account::score, amount);
    };
    orm::session edits(db);
    auto *tracked = edits.find<Account>(id);
    check_not_null(tracked);
    auto pending = debit(4);
    check_equal(peer.patch<Account>(id).increment(&Account::score, 3).affected(), UINT64_C(1));
    check_equal(std::move(pending).affected(), UINT64_C(1));
    check_equal(current(), 9);
    check_equal(debit(10).affected(), UINT64_C(0));
    check_true(rejected(db.patch<Account>(id).set(&Account::code, 2)
        .decrement(&Account::score, 10).execute(), "CHECK constraint"));
    check_true(db.select<Account>().where_key(id).where(&Account::code, 1).exists());
    check_equal(current(), 9);
    check_equal(tracked->score, 10);
    tracked->score = 8;
    check_equal(association_status([&] { edits.commit(); }), ORM_STATUS_CONSTRAINT);
    check_equal(current(), 9);
    auto tx = db.begin();
    check_equal(debit(9).affected(tx), UINT64_C(1));
    check_equal(debit(1).affected(tx), UINT64_C(0));
    tx.rollback();
    check_equal(current(), 9);
    auto reference = db.begin();
    const auto raw_debit = [&](int amount) {
      return db.raw("update accounts set points = points - ? where account_id = ? and points >= ?")
          .bind(amount).bind(id).bind(amount).affected(reference);
    };
    check_equal(raw_debit(9), UINT64_C(1));
    check_equal(raw_debit(1), UINT64_C(0));
    reference.rollback();
    check_equal(current(), 9);
    check_equal(db.patch<Account>(id).increment(&Account::code).set(&Account::score, 8)
        .where(&Account::score, orm::compare::ge, 9).affected(), UINT64_C(1));
    const auto updated = db.select<Account>().where_key(id).one();
    check_equal(updated->code, 2);
    check_equal(updated->score, 8);
    check_equal(db.remove<Account>(id).affected(), UINT64_C(1));
  }

  it("guards a renamed column against a peer write in the same keyed UPDATE") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    auto peer = owner.connect(schema_database());
    execute(db.raw("insert into accounts(account_id,tenant,code,points) values(-301,301,1,10)").execute());
    const auto original = db.select<Account>().where_key(-301).one();
    auto pending = db.patch<Account>(original->id).expect(&Account::score, original->score)
        .set(&Account::score, 11);
    check_equal(peer.patch<Account>(-301).expect(&Account::score, 10)
        .set(&Account::score, 12).affected(), UINT64_C(1));
    check_equal(std::move(pending).affected(), UINT64_C(0));
    const auto current = db.select<Account>().where_key(-301).one();
    check_equal(current->score, 12);
    check_equal(db.remove<Account>(-301).affected(), UINT64_C(1));
  }

  it("returns the generated key from the SQLite upsert statement and rolls back both branches") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    auto tx = db.begin();
    const auto save = [&](int score) {
      return db.raw("insert into accounts(tenant,code,points) values(?,?,?) "
                    "on conflict(tenant,code) do update set points=excluded.points "
                    "where accounts.points<>excluded.points "
                    "returning account_id as id, tenant, code, points as score")
          .bind(302).bind(1).bind(score);
    };
    auto insert = save(10);
    check_equal(association_status([&] { (void)std::move(insert).affected(tx); }), ORM_STATUS_INVALID_ARGUMENT);
    const auto created = std::move(insert).one<Account>(tx);
    check_true(created->id > 0);
    check_equal(created->score, 10);
    {
      auto rows = save(15).open<Account>(tx);
      Account updated{};
      check_equal(rows.next(updated).kind, CFLOW_STEP_VALUE);
      check_equal(updated.id, created->id);
      check_equal(updated.score, 15);
      Account extra{};
      check_equal(rows.next(extra).kind, CFLOW_STEP_DONE);
    }
    check_false(static_cast<bool>(save(15).first<Account>(tx)));
    const auto same_tenant = orm::field(&Account::tenant) == 302;
    check_equal(db.from<Account>().where(same_tenant).count(tx), INT64_C(1));
    tx.rollback();
    check_false(db.select<Account>().where(same_tenant).exists());
  }

  it("rejects a stale session across connections and rolls back an earlier insert") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    auto peer = owner.connect(schema_database());
    execute(db.raw("insert into accounts(account_id,tenant,code,points) values(-101,101,1,10)").execute());
    orm::session edits(db);
    edits.insert(Entry{7, -101});
    auto *local = edits.find<Account>(-101);
    check_not_null(local);
    local->score = 11;

    orm::session concurrent(peer);
    auto *other = concurrent.find<Account>(-101);
    check_not_null(other);
    other->score = 12;
    check_equal(concurrent.commit(), std::size_t{1});

    // SQL determines membership. The session still owns the edited object and its original 10.
    auto matches = edits.load(db.select<Account>().where_key(-101)
        .where(orm::field(&Account::score) == 12));
    check_equal(matches.size(), std::size_t{1});
    check_true(matches.at(0) == local);
    check_equal(local->score, 11);
    check_equal(association_status([&] { edits.commit(); }), ORM_STATUS_CONSTRAINT);
    check_equal(association_status([&] { edits.commit(); }), ORM_STATUS_INVALID_STATE);
    check_equal(local->score, 11);
    orm::session verify(peer);
    check_null(verify.find<Entry>(-101, 7));
    auto *current = verify.find<Account>(-101);
    check_not_null(current);
    check_equal(current->score, 12);
    execute(db.remove<Account>(-101).execute());
  }

  it("merges disjoint column edits from two independent sessions") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    auto peer = owner.connect(schema_database());
    execute(db.raw("insert into accounts(account_id,tenant,code,points) values(-102,102,1,10)").execute());
    orm::session left(db), right(peer);
    auto *a = left.find<Account>(-102);
    auto *b = right.find<Account>(-102);
    check_not_null(a);
    check_not_null(b);
    a->score = 20;
    b->code = 2;
    check_equal(left.commit(), std::size_t{1});
    check_equal(right.commit(), std::size_t{1});
    check_equal(b->score, 10);
    orm::session verify(db);
    auto *merged = verify.find<Account>(-102);
    check_not_null(merged);
    check_equal(merged->score, 20);
    check_equal(merged->code, 2);
    execute(db.remove<Account>(-102).execute());
  }

  it("isolates uncommitted writes and keeps an already read entity stable after peer commit") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    auto peer = owner.connect(schema_database());
    execute(db.raw("insert into accounts(account_id,tenant,code,points) values(-103,103,1,10)").execute());
    auto tx = db.begin(ORM_ISOLATION_SERIALIZABLE);
    execute(db.patch<Account>(-103).set(&Account::score, 30).execute(tx));
    {
      auto rows = db.select<Account>().where_key(-103).open(tx);
      Account row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.score, 30);
    }
    orm::session reader(peer);
    auto *original = reader.find<Account>(-103);
    check_not_null(original);
    check_equal(original->score, 10);
    tx.commit();
    check_true(reader.find<Account>(-103) == original);
    check_equal(original->score, 10);
    check_equal(reader.commit(), std::size_t{0});
    orm::session next(peer);
    auto *changed = next.find<Account>(-103);
    check_not_null(changed);
    check_equal(changed->score, 30);
    execute(db.remove<Account>(-103).execute());
  }

  it("shares generated entities across selections, composite keys and both relationship directions") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer primary key, tenant integer, code integer, points integer)").execute());
    execute(db.raw("create table entries(sequence integer, account integer, primary key(account,sequence))").execute());
    execute(db.raw("insert into accounts values(1,1,11,7),(2,2,22,8),(3,3,33,9)").execute());
    execute(db.raw("insert into entries values(10,1),(11,1),(12,2)").execute());
    orm::session session(db);
    auto *first = session.find<Entry>(1,10);
    check_not_null(first);
    auto accounts = session.load(db.select<Account>().order_by(&Account::id, ORM_ORDER_ASCENDING));
    accounts.at(0)->score = 90;
    accounts.push_back(accounts.at(0));
    auto children = session.has_many<Entry>(accounts, {"owner", 2});
    check_equal(children.query_count(), std::size_t{2});
    check_equal(children.row_count(), std::size_t{3});
    check_equal(children[0].size(), std::size_t{2});
    check_true(&children[0] == &children[3]);
    check_true(children[2].empty());
    check_true(children[0].at(0) == first || children[0].at(1) == first);
    auto parents = session.belongs_to<Account>(children[0]);
    auto via_owner = orm::via(&Entry::account);
    via_owner.batch_size = 2;
    auto typed_children = session.has_many<Entry>(accounts, via_owner);
    check_equal(typed_children.query_count(), std::size_t{2});
    check_equal(typed_children[0].size(), children[0].size());
    auto typed_parents = session.belongs_to<Account>(typed_children[0], via_owner);
    check_equal(typed_parents.query_count(), std::size_t{0});
    check_true(typed_parents[0] == accounts[0]);
    check_equal(parents.query_count(), std::size_t{0});
    check_equal(parents.row_count(), std::size_t{1});
    check_true(parents[0] == accounts[0]);
    check_true(parents[0] == parents[1]);
    check_equal(parents[1]->score, 90);
    parents[1]->score = 91;
    check_equal(session.size(), std::size_t{6});
    orm::session other(db);
    auto *foreign = other.find<Account>(1);
    check_equal(association_status([&] { (void)session.has_many<Entry>(std::array{foreign}); }),
                ORM_STATUS_INVALID_ARGUMENT);
    check_equal(association_status([&] { (void)session.has_many<Receipt>(children[0]); }),
                ORM_STATUS_INVALID_STATE);
    check_equal(session.commit(), std::size_t{1});
    orm::session verify(db);
    check_equal(verify.find<Account>(1)->score, 91);
    check_equal(parents[0]->score, 91);
  }

  it("resolves alternate composite keys with SQL and keeps one editable object per primary key") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    check_true(orm::sqlite_schema_diff<AccountLink>(db).empty());
    execute(db.raw("insert into accounts(account_id,tenant,code,points) values"
                   "(-301,301,1,10),(-302,301,2,20),(-303,302,1,30)").execute());
    execute(db.raw("insert into account_links values(1,301,1),(2,301,2),(3,301,1),(4,302,1)").execute());
    orm::session edits(db);
    auto *known = edits.find<Account>(-301);
    check_not_null(known);
    known->score = 11;
    const auto links = edits.load(db.select<AccountLink>().order_by(&AccountLink::id, ORM_ORDER_ASCENDING));
    auto by_code = orm::via(&AccountLink::tenant, &AccountLink::code);
    by_code.batch_size = 2;
    auto parents = edits.belongs_to<Account>(links, by_code);
    check_equal(parents.query_count(), std::size_t{2});
    check_equal(parents.row_count(), std::size_t{3});
    check_true(parents[0] == known && parents[2] == known);
    check_equal(parents[0]->score, 11);
    check_equal(parents[1]->id, -302);
    check_equal(parents[3]->id, -303);
    links.at(0)->code = 2;
    const auto current = edits.belongs_to<Account>(links, by_code);
    check_equal(current.query_count(), std::size_t{2});
    check_true(current[0] == parents[1]);
    check_true(parents[0] == known);
    const auto children = edits.has_many<AccountLink>(std::array{known, parents[1], known}, by_code);
    check_equal(children.query_count(), std::size_t{1});
    check_true(&children[0] == &children[2]);
    // SQL still matches the original stored link, whose managed object has a local edit.
    check_equal(children[0].size(), std::size_t{2});
    check_true(std::find(children[0].begin(), children[0].end(), links.at(0)) != children[0].end());
    check_equal(edits.size(), std::size_t{7});
    check_equal(edits.commit(), std::size_t{2});
    orm::session verify(db);
    const auto changed = verify.belongs_to<Account>(std::array{verify.find<AccountLink>(1)}, by_code);
    check_equal(changed[0]->id, -302);
    check_equal(verify.find<Account>(-301)->score, 11);
    execute(db.raw("delete from account_links where id between 1 and 4").execute());
    execute(db.raw("delete from accounts where account_id between -303 and -301").execute());
  }

  it("rewinds duplicate parent identities across batches without losing the previous session edits") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_result_rows(4));
    execute(db.raw("create table accounts(account_id integer, tenant integer, code integer, points integer)").execute());
    execute(db.raw("create table account_links(id integer primary key, owner_tenant integer, owner_code integer)").execute());
    execute(db.raw("insert into account_links values(1,1,10),(2,1,20)").execute());
    execute(db.raw("insert into accounts values(7,1,10,30),(7,1,20,40)").execute());
    orm::session edits(db);
    auto links = edits.load(db.select<AccountLink>().order_by(&AccountLink::id, ORM_ORDER_ASCENDING));
    auto *first = links.at(0);
    first->code = 20;
    links.at(1)->code = 10;
    constexpr orm::association_options one_at_a_time{vstr{"by_code!", 7}, 1};
    static_assert(one_at_a_time.foreign_key == "by_code");
    check_equal(association_status([&] {
      (void)edits.belongs_to<Account>(links, one_at_a_time);
    }), ORM_STATUS_CONSTRAINT);
    check_equal(edits.size(), std::size_t{2});
    check_true(edits.find<AccountLink>(1) == first);
    check_equal(first->code, 20);
    execute(db.raw("update accounts set account_id=8 where code=20").execute());
    const auto parents = edits.belongs_to<Account>(links, one_at_a_time);
    check_equal(parents.query_count(), std::size_t{2});
    check_equal(parents[0]->id, 8);
    check_equal(parents[1]->id, 7);
    check_equal(edits.size(), std::size_t{4});
    check_equal(edits.commit(), std::size_t{2});
  }

  it("retains owned BLOB keys independently of the lookup buffer and clears failed associations") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_result_rows(2));
    execute(db.raw("create table binary_assets(identifier blob primary key, revision integer)").execute());
    execute(db.raw("create table binary_refs(id integer, asset blob)").execute());
    execute(db.raw("insert into binary_assets values(x'00ff',7),(x'0000',8)").execute());
    execute(db.raw("insert into binary_refs values(1,x'00ff'),(2,x'00ff')").execute());
    orm::session session(db);
    unsigned char key[] = {0,255};
    auto *asset = session.find<BinaryAsset>(orm_blob_t{key,2});
    check_not_null(asset);
    key[1] = 0;
    check_equal(asset->identifier.data[1], (unsigned char)255);
    check_equal(association_status([&] { (void)session.has_many<BinaryRef>(std::array{asset}); }),
                ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(session.size(), std::size_t{1});
    check_equal(session.find<BinaryAsset>(orm_blob_t{key,2})->revision, 8);
    key[1] = 255;
    check_true(asset == session.find<BinaryAsset>(orm_blob_t{key,2}));
    asset->revision = 9;
    check_equal(session.commit(), std::size_t{1});
    db.close();
    check_equal(asset->identifier.data[1], (unsigned char)255);
  }

  it("tracks generated BLOB keys across queue growth and owns staged command bytes") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table binary_assets(identifier blob primary key, revision integer)").execute());
    execute(db.raw("insert into binary_assets values(x'0001',1),(x'00ff',2)").execute());
    unsigned char original[] = {0,1}, duplicate[] = {0,1}, erased[] = {0,255};
    BinaryAsset row{{original,2},1}, same{{duplicate,2},1};
    orm::unit_of_work work(db);
    work.track(row);
    work.remove<BinaryAsset>(orm_blob_t{erased,2});
    erased[1] = 1;
    unsigned char key[] = {0,0};
    for (int n = 2; n <= 32; ++n) {
      key[1] = static_cast<unsigned char>(n);
      work.insert(BinaryAsset{{key,2},n});
    }
    key[1] = 0;
    check_equal(association_status([&] { work.track(same); }), ORM_STATUS_INVALID_ARGUMENT);
    row.revision = 12;
    check_equal(work.commit(), std::size_t{33});
    auto rows = db.select<BinaryAsset>().order_by(&BinaryAsset::identifier, ORM_ORDER_ASCENDING).open();
    BinaryAsset actual{};
    for (int n = 1; n <= 32; ++n) {
      check_equal(rows.next(actual).kind, CFLOW_STEP_VALUE);
      check_equal(actual.identifier.size, std::size_t{2});
      check_equal(actual.identifier.data[1], static_cast<unsigned char>(n));
      check_equal(actual.revision, n == 1 ? 12 : n);
      cmeta_data_value_destroy(&orm::row_data<BinaryAsset>(), &actual);
    }
    check_equal(rows.next(actual).kind, CFLOW_STEP_DONE);
  }

  it("deduplicates more input rows than a full parameter batch can hold") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer, tenant integer, code integer, points integer)").execute());
    execute(db.raw("with recursive ids(n) as (select 1 union all select n+1 from ids where n<300)"
                   " insert into accounts select n,1,n,n from ids").execute());
    std::vector<Entry> entries;
    for (int i = 0; i < 600; ++i) entries.push_back({i, i % 300 + 1});
    const auto parents = orm::belongs_to<Account>(db, entries, {"owner", 100});
    check_equal(parents.size(), std::size_t{600});
    check_equal(parents.row_count(), std::size_t{300});
    check_equal(parents.query_count(), std::size_t{3});
    check_equal(parents[299]->score, 300);
    check_true(parents[299] == parents[599]);
  }

  it("rejects a closed connection even when no association query is needed") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    const std::array<Account, 0> accounts{};
    db.close();
    check_equal(association_status([&] { (void)orm::has_many<Entry>(db, accounts); }),
                ORM_STATUS_INVALID_STATE);
  }

  it("checks transaction handles on empty ranges and ownership before executing a batch") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    auto other = owner.connect(memory_database());
    const std::array<Entry, 0> none{};
    const Entry entries[] = {{10,1}};
    auto initial = db.begin();
    auto tx = std::move(initial);
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(db, initial, none); }),
                ORM_STATUS_INVALID_STATE);
    const auto empty = orm::belongs_to<Account>(db, tx, none);
    check_equal(empty.query_count(), std::size_t{0});
    check_equal(empty.size(), std::size_t{0});
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(other, tx, entries); }),
                ORM_STATUS_INVALID_STATE);
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(other, tx, none); }),
                ORM_STATUS_INVALID_STATE);
    tx.rollback();
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(db, tx, none); }),
                ORM_STATUS_INVALID_STATE);
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(db, tx, entries); }),
                ORM_STATUS_INVALID_STATE);
  }

  it("closes the source cursor before loading every association on the same transaction") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    auto other = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer, tenant integer, code integer, points integer)").execute());
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("insert into accounts values(1,1,11,7),(2,2,22,8),(3,3,33,9)").execute());
    auto wrong = other.select<Account>();
    check_equal(association_status([&] { (void)orm::has_many<Entry>(db, std::move(wrong)); }),
                ORM_STATUS_INVALID_ARGUMENT);
    auto tx = db.begin();
    execute(db.raw("insert into entries values(10,1),(11,1),(12,2)").execute(tx));
    auto source = db.select<Account>()
        .where(orm::field(&Account::score) >= 7).order_by(&Account::id, ORM_ORDER_DESCENDING);
    auto foreign = other.begin();
    check_equal(association_status([&] { (void)orm::has_many<Entry>(db, foreign, std::move(source)); }),
                ORM_STATUS_INVALID_STATE);
    foreign.rollback();
    auto accounts = orm::has_many<Entry>(db, tx, std::move(source));
    check_equal(accounts.query_count(), std::size_t{2});
    check_equal(accounts.size(), std::size_t{3});
    check_equal(accounts.source(0).id, 3);
    check_true(accounts[0].empty());
    check_equal(accounts[1].at(0)->sequence, 12);
    check_equal(accounts[2].size(), std::size_t{2});
    auto entries = orm::belongs_to<Account>(db, tx, db.select<Entry>()
        .order_by(&Entry::sequence, ORM_ORDER_ASCENDING));
    tx.rollback();
    check_equal(entries.query_count(), std::size_t{2});
    check_equal(entries.source(0).sequence, 10);
    check_true(entries[0] == entries[1]);
    check_equal(entries[2]->code, 22);
    auto empty = orm::belongs_to<Account>(db, db.select<Entry>());
    check_equal(empty.size(), std::size_t{0});
    check_equal(empty.query_count(), std::size_t{1});
  }

  it("loads both directions once per distinct key batch and preserves input positions") {
    auto owner = sqlite_runtime();
    auto initial = owner.connect(memory_database().max_parameters(2));
    auto db = std::move(initial);
    execute(db.raw("create table accounts(account_id integer, tenant integer, code integer, points integer)").execute());
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("insert into accounts values(1,1,11,7),(2,2,22,8),(3,3,33,9)").execute());
    execute(db.raw("insert into entries values(11,1),(12,1),(21,2)").execute());
    std::array<Account, 4> accounts{{{2,0,0,0},{1,0,0,0},{2,0,0,0},{3,0,0,0}}};
    auto children = orm::has_many<Entry>(db, accounts);
    check_equal(children.size(), std::size_t{4});
    check_equal(children.row_count(), std::size_t{3});
    check_equal(children.query_count(), std::size_t{2});
    check_equal(children[0].size(), std::size_t{1});
    check_equal(children[0].at(0)->sequence, 21);
    check_equal(children[1].size(), std::size_t{2});
    check_true(&children[0] == &children[2]);
    check_true(children[3].empty());
    const Entry entries[] = {{10,2}, {20,1}, {30,1}, {40,2}};
    auto parents = orm::belongs_to<Account>(db, entries, {"owner"});
    check_equal(parents.query_count(), std::size_t{1});
    check_equal(parents.row_count(), std::size_t{2});
    check_equal(parents[0]->score, 8);
    check_equal(parents[1]->code, 11);
    check_true(parents[0] == parents[3]);
    check_true(parents[1] == parents[2]);
    auto empty = orm::has_many<Entry>(db, std::vector<Account>{});
    check_equal(empty.query_count(), std::size_t{0});
    check_equal(empty.size(), std::size_t{0});
    check_equal(association_status([&] { (void)orm::has_many<Entry>(db, accounts, {"", 0}); }),
                ORM_STATUS_INVALID_ARGUMENT);
  }

  it("resolves named foreign keys and rejects ambiguous, dangling or nonunique parents") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer, tenant integer, code integer, points integer)").execute());
    execute(db.raw("insert into accounts values(1,1,11,7),(2,2,22,8)").execute());
    const Transfer transfers[] = {{2,1}, {1,2}};
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(db, transfers); }),
                ORM_STATUS_INVALID_ARGUMENT);
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(db, transfers, {"missing"}); }),
                ORM_STATUS_INVALID_ARGUMENT);
    auto senders = orm::belongs_to<Account>(db, transfers, {"payer"});
    auto receivers = orm::belongs_to<Account>(db, transfers, {"payee"});
    check_equal(senders[0]->id, 2);
    check_equal(receivers[0]->id, 1);
    auto sender = orm::via(&Transfer::sender);
    sender.batch_size = 1;
    auto by_sender = orm::belongs_to<Account>(db, transfers, sender);
    auto by_recipient = orm::belongs_to<Account>(db, transfers, orm::via(&Transfer::recipient));
    check_equal(by_sender.query_count(), std::size_t{2});
    check_equal(by_sender[0]->id, senders[0]->id);
    check_equal(by_recipient[0]->id, receivers[0]->id);
    check_equal(by_recipient[1]->id, receivers[1]->id);
    sender.batch_size = 0;
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(db, transfers, sender); }),
                ORM_STATUS_INVALID_ARGUMENT);
    int Transfer::*missing = nullptr;
    check_equal(association_status([&] { (void)orm::via(missing); }), ORM_STATUS_INVALID_ARGUMENT);
    const Entry orphan[] = {{10,1},{11,404}};
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(db, orphan, {"owner", 1}); }),
                ORM_STATUS_CONSTRAINT);
    execute(db.raw("insert into accounts values(1,1,12,9)").execute());
    check_equal(association_status([&] { (void)orm::belongs_to<Account>(db, transfers, {"payee"}); }),
                ORM_STATUS_CONSTRAINT);
  }

  it("keeps composite key tuples together and uses the supplied transaction for every batch") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_predicates(4));
    execute(db.raw("create table receipts(owner_id integer, entry_no integer, amount integer)").execute());
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("insert into entries values(12,1),(11,2),(13,3)").execute());
    const Entry entries[] = {{12,1},{11,2},{13,3}};
    auto tx = db.begin();
    execute(db.raw("insert into receipts values(1,12,5),(2,11,6),(1,11,99),(2,12,99),(3,13,7)").execute(tx));
    auto receipts = orm::has_many<Receipt>(db, tx, entries);
    check_equal(receipts.query_count(), std::size_t{2});
    check_equal(receipts.row_count(), std::size_t{3});
    check_equal(receipts[0].at(0)->amount, 5);
    check_equal(receipts[1].at(0)->amount, 6);
    const Receipt input[] = {{2,11,6},{1,12,5}};
    auto parents = orm::belongs_to<Entry>(db, tx, input);
    check_equal(parents.query_count(), std::size_t{1});
    check_equal(parents[0]->sequence, 11);
    const auto original = orm::via(&Receipt::owner, &Receipt::number);
    auto children = orm::has_many<Receipt>(db, tx, entries, original);
    check_equal(children.row_count(), std::size_t{3});
    check_equal(children[0].at(0)->amount, 5);
    auto selection = db.select<Receipt>().where(orm::field(&Receipt::amount) < 10)
        .order_by(&Receipt::amount, ORM_ORDER_ASCENDING);
    const auto reject = [&](auto selector) {
      return association_status([&] { (void)orm::belongs_to<Entry>(db, tx, std::move(selection), selector); });
    };
    check_equal(reject(orm::via(&Receipt::number, &Receipt::owner)), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(reject(orm::via(&Receipt::owner)), ORM_STATUS_INVALID_ARGUMENT);
    check_equal(reject(orm::via(&Receipt::owner, &Receipt::amount)), ORM_STATUS_INVALID_ARGUMENT);
    auto matched = orm::belongs_to<Entry>(db, tx, std::move(selection), original);
    check_equal(matched.query_count(), std::size_t{3});
    check_equal(matched.source(0).amount, 5);
    check_equal(matched[0]->sequence, 12);
    check_equal(matched[1]->sequence, 11);
    tx.rollback();
    check_equal(receipts[2].at(0)->amount, 7);
    auto after = orm::has_many<Receipt>(db, entries, original);
    check_equal(after.row_count(), std::size_t{0});
    check_equal(association_status([&] { (void)orm::has_many<Receipt>(db, tx, entries); }),
                ORM_STATUS_INVALID_STATE);
  }

  it("owns decoded buffers and splits binary-safe text keys by parameter bytes") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_parameter_bytes(4));
    execute(db.raw("create table attachments(account integer, label text, payload blob)").execute());
    execute(db.raw("insert into attachments values(1,'a'||char(0)||'b',x'00ff'),(2,'cd',x'fe')").execute());
    char first[] = {'a',0,'b'}, second[] = {'c','d'};
    const Bookmark marks[] = {{{first, sizeof(first)}}, {{second, sizeof(second)}}, {{first, sizeof(first)}}};
    auto items = orm::belongs_to<Attachment>(db, marks);
    first[0] = 'x';
    auto retained = std::move(items);
    db.close();
    check_equal(retained.query_count(), std::size_t{2});
    check_true(retained[0] == retained[2]);
    check_equal(retained[0]->label.size, std::size_t{3});
    check_equal(retained[0]->label.data[0], 'a');
    check_equal(retained[0]->payload.data[1], (unsigned char)255);
    check_equal(retained[1]->account, 2);
  }

  it("matches empty and embedded-zero BLOB keys against generated SQLite tables") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    check_true(orm::sqlite_schema_diff<BinaryAsset>(db).empty());
    check_true(orm::sqlite_schema_diff<BinaryRef>(db).empty());
    execute(db.raw("insert into binary_assets values(x'00ff',7),(x'0000',8),(x'',9)").execute());
    execute(db.raw("insert into binary_refs values(1,x'0000'),(2,x'00ff'),(3,x''),(4,x'00ff')").execute());
    auto assets = orm::belongs_to<BinaryAsset>(db, db.select<BinaryRef>()
        .order_by(&BinaryRef::id, ORM_ORDER_ASCENDING));
    check_equal(assets.query_count(), std::size_t{2});
    check_equal(assets.row_count(), std::size_t{3});
    check_equal(assets.source(1).asset.size, std::size_t{2});
    check_equal(assets[0]->revision, 8);
    check_equal(assets[1]->revision, 7);
    check_equal(assets[2]->revision, 9);
    check_true(assets[1] == assets[3]);
  }

  it("bounds the complete related set and rejects keys that cannot fit even one batch") {
    auto owner = sqlite_runtime();
    const Account accounts[] = {{1,0,0,0},{2,0,0,0}};
    auto db = owner.connect(memory_database().max_result_rows(2));
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("insert into entries values(10,1),(11,1),(12,2)").execute());
    check_equal(association_status([&] { (void)orm::has_many<Entry>(db, accounts, {"owner",1}); }),
                ORM_STATUS_LIMIT_EXCEEDED);
    auto small = owner.connect(memory_database().max_parameters(1));
    const Entry entries[] = {{1,1}};
    check_equal(association_status([&] { (void)orm::has_many<Receipt>(small, entries); }),
                ORM_STATUS_LIMIT_EXCEEDED);
    auto bytes = owner.connect(memory_database().max_parameter_bytes(1));
    char name[] = "ab";
    const Bookmark too_long[] = {{{name,2}}};
    check_equal(association_status([&] { (void)orm::belongs_to<Attachment>(bytes, too_long); }),
                ORM_STATUS_LIMIT_EXCEEDED);
    auto bounded = owner.connect(memory_database().max_result_bytes(128));
    execute(bounded.raw("create table attachments(account integer, label text, payload blob)").execute());
    execute(bounded.raw("insert into attachments values(1,'a',zeroblob(64)),(2,'b',zeroblob(64))").execute());
    check_equal(association_status([&] { (void)orm::has_many<Attachment>(bounded, accounts, {"",1}); }),
                ORM_STATUS_LIMIT_EXCEEDED);
    const Account first[] = {{1,0,0,0}};
    auto single = orm::has_many<Attachment>(bounded, first);
    check_equal(single[0].at(0)->payload.size, std::size_t{64});
  }

  it("keeps exact integer extrema and filters floating extrema without truncating thresholds") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table metrics(units integer, cost real)").execute());
    const auto lowest = orm::min(&Metric::cost);
    const auto highest = orm::max(&Metric::cost);
    const auto minimum = orm::min(&Metric::units);
    const auto maximum = orm::max(&Metric::units);
    {
      auto empty = db.from<Metric>().project(orm::as(minimum, &Metric::units),
                                             orm::as(highest, &Metric::cost)).open();
      Metric result{};
      check_equal(empty.next(result).kind, CFLOW_STEP_ERROR);
    }
    execute(db.raw("insert into metrics values(-9223372036854775808,-1.75),"
                   "(9223372036854775807,2.25),(NULL,NULL)").execute());
    const auto low = db.from<Metric>().having(lowest < -1.5).having(maximum == INT64_MAX)
        .project(orm::as(minimum, &Metric::units), orm::as(lowest, &Metric::cost)).one();
    check_equal(low->units, INT64_MIN);
    check_true(low->cost == -1.75);
    const auto high = db.from<Metric>().having(highest > 2.125).having(minimum == INT64_MIN)
        .project(orm::as(maximum, &Metric::units), orm::as(highest, &Metric::cost)).one();
    check_equal(high->units, INT64_MAX);
    check_true(high->cost == 2.25);
    check_equal(association_status([&] { (void)(lowest >= std::numeric_limits<double>::infinity()); }),
                ORM_STATUS_OUT_OF_RANGE);
    check_equal(association_status([&] { (void)(maximum < UINT64_MAX); }), ORM_STATUS_OUT_OF_RANGE);
  }

  it("sums real values and fails on integer overflow or a NULL nonnullable result") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table metrics(units integer, cost real)").execute());
    auto summed = [&] {
      return db.from<Metric>().project(orm::as(orm::sum(&Metric::units), &Metric::units),
                                       orm::as(orm::sum(&Metric::cost), &Metric::cost)).open();
    };
    Metric result{};
    {
      auto rows = summed();
      check_equal(rows.next(result).kind, CFLOW_STEP_ERROR);
    }
    execute(db.raw("insert into metrics values(9223372036854775806,1.25),(1,0.5)").execute());
    {
      auto rows = summed();
      check_equal(rows.next(result).kind, CFLOW_STEP_VALUE);
      check_equal(result.units, INT64_MAX);
      check_true(result.cost == 1.75);
    }
    execute(db.raw("insert into metrics values(1,0)").execute());
    auto rows = summed();
    result = {};
    check_equal(rows.next(result).kind, CFLOW_STEP_ERROR);
    check_equal(result.units, INT64_C(0));
  }

  it("counts filtered join rows in SQL even when the result budget permits only one row") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_result_rows(1));
    execute(db.raw("create table accounts(account_id integer primary key, points integer)").execute());
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("insert into accounts values(1,5),(2,9),(3,12)").execute());
    execute(db.raw("insert into entries values(8,1),(9,1),(10,2)").execute());
    auto joined = [&] {
      return db.from<Account>().left_join(&Account::id, &Entry::account);
    };
    check_equal(joined().count(), INT64_C(4));
    auto matching = joined();
    matching.where(&Entry::account, 1).where(&Account::score, 5);
    check_equal(std::move(matching).count(), INT64_C(2));
    const auto latest = joined().where(&Account::score, 5)
        .order_by(&Entry::sequence, orm::order::desc).limit(1)
        .project(orm::as(&Entry::sequence, &Points::total)).one();
    check_equal(latest->total, 9);
    const auto first = joined().where(&Account::score, 5).order_by(&Entry::sequence).limit(1)
        .project(orm::as(&Entry::sequence, &Points::total)).one();
    check_equal(first->total, 8);
    check_equal(joined().where((orm::field(&Account::score) > 10) ||
                               (orm::field(&Entry::sequence) == 9)).count(), INT64_C(2));
    check_equal(joined().where(orm::field(&Account::score) < 0).count(), INT64_C(0));
    const auto projected = joined().project(orm::as(orm::count(), &RowCount::n)).one();
    check_equal(projected->n, INT64_C(4));
    bool exceeded = false;
    try { (void)joined().project(orm::as(&Account::id, &Points::total)).one(); }
    catch (const orm::flow_error &) { exceeded = true; }
    check_true(exceeded);
    check_equal(db.from<Entry>().count(), INT64_C(3));
  }

  it("deduplicates projected JOIN pairs and validates all sort keys before consuming the relation") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer, points integer)").execute());
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("insert into accounts values(1,10),(2,20),(3,20)").execute());
    execute(db.raw("insert into entries values(1,1),(2,2),(3,3),(4,3)").execute());
    auto joined = [&] {
      return db.from<Entry>().distinct().inner_join(&Entry::account, &Account::id)
          .order_by(&Account::score, orm::order::desc).then_by(&Entry::account, orm::order::desc);
    };
    const auto account = orm::as(&Entry::account, &AccountScore::account);
    const auto score = orm::as(&Account::score, &AccountScore::score);
    auto relation = joined();
    check_equal(association_status([&] {
      (void)std::move(relation).project(orm::as(&Account::score, &Points::total));
    }), ORM_STATUS_INVALID_ARGUMENT);
    const auto page = std::move(relation).limit(1).offset(1)
        .project(account, score).one();
    check_equal(page->account, 2);
    check_equal(page->score, 20);
    auto grouped = joined().group_by(&Account::score);
    check_equal(association_status([&] {
      (void)std::move(grouped).project(account, score);
    }), ORM_STATUS_INVALID_ARGUMENT);
    grouped.group_by(&Entry::account);
    const auto top = std::move(grouped).project(account, score).first();
    check_equal(top->account, 3);
    check_equal(top->score, 20);
    auto distinct = db.from<Entry>().inner_join(&Entry::account, &Account::id);
    distinct.distinct().order_by(&Account::score).then_by(&Entry::account);
    const auto low = std::move(distinct).project(account, score).first();
    check_equal(low->account, 1);
  }

  it("rejects ambiguous count clauses before consuming the relation, including clauses before a join") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_result_rows(2));
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("insert into entries values(8,1),(9,1)").execute());
    auto grouped = db.from<Entry>().group_by(&Entry::account);
    check_equal(association_status([&] { (void)std::move(grouped).count(); }), ORM_STATUS_INVALID_STATE);
    const auto total = std::move(grouped).project(orm::as(orm::count(), &RowCount::n)).one();
    check_equal(total->n, INT64_C(2));
    const auto reject = [](auto input) {
      return association_status([&] { (void)std::move(input).count(); });
    };
    check_equal(reject(db.from<Entry>().having(orm::count() > 0)), ORM_STATUS_INVALID_STATE);
    check_equal(reject(db.from<Entry>().distinct()), ORM_STATUS_INVALID_STATE);
    check_equal(reject(db.from<Entry>().distinct().inner_join(&Entry::account, &Account::id)),
                ORM_STATUS_INVALID_STATE);
    check_equal(reject(db.from<Entry>().order_by(&Entry::account, ORM_ORDER_ASCENDING)),
                ORM_STATUS_INVALID_STATE);
    check_equal(reject(db.from<Entry>().order_by(&Entry::account)), ORM_STATUS_INVALID_STATE);
    check_equal(reject(db.from<Entry>().offset(0)), ORM_STATUS_INVALID_STATE);
    check_equal(reject(db.from<Entry>().limit(0)), ORM_STATUS_INVALID_STATE);
    check_equal(reject(db.from<Entry>().limit(1).inner_join(&Entry::account, &Account::id)),
                ORM_STATUS_INVALID_STATE);
    auto intact = db.from<Entry>();
    check_equal(association_status([&] { intact.then_by(&Entry::sequence); }), ORM_STATUS_INVALID_STATE);
    check_equal(association_status([&] { intact.order_by(&Entry::account, static_cast<orm::order>(9)); }),
                ORM_STATUS_INVALID_STATE);
    check_equal(association_status([&] { intact.limit(3); }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(std::move(intact).count(), INT64_C(2));
  }

  it("groups a LEFT JOIN, filters aggregates after WHERE and distinguishes COUNT(*) from COUNT(field)") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer, points integer)").execute());
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("insert into accounts values(1,5),(2,9),(3,12),(4,1)").execute());
    execute(db.raw("insert into entries values(8,1),(9,1),(10,2),(11,4)").execute());
    auto tx = db.begin();
    {
      auto rows = db.from<Account>().left_join(&Account::id, &Entry::account)
          .having(orm::count() >= 1).having(orm::avg(&Account::score) >= 4.5)
          .where(orm::field(&Account::id) != 2)
          .group_by(&Account::id).order_by(&Account::id, ORM_ORDER_ASCENDING)
          .project(orm::as(orm::sum(&Account::score), &Totals::total),
                   orm::as(&Account::id, &Totals::account),
                   orm::as(orm::count(&Entry::sequence), &Totals::matched),
                   orm::as(orm::avg(&Account::score), &Totals::mean),
                   orm::as(orm::count(), &Totals::rows)).open(tx);
      Totals t{};
      check_equal(rows.next(t).kind, CFLOW_STEP_VALUE);
      check_equal(t.account, 1);
      check_equal(t.rows, INT64_C(2));
      check_equal(t.matched, INT64_C(2));
      check_equal(t.total, INT64_C(10));
      check_true(t.mean == 5.0);
      check_equal(rows.next(t).kind, CFLOW_STEP_VALUE);
      check_equal(t.account, 3);
      check_equal(t.rows, INT64_C(1));
      check_equal(t.matched, INT64_C(0));
      check_equal(t.total, INT64_C(12));
      check_equal(rows.next(t).kind, CFLOW_STEP_DONE);
    }
    const auto sequence = &Entry::sequence;
    const auto matched = db.from<Account>().left_join(&Account::id, &Entry::account)
        .group_by(&Account::id).having(orm::count_distinct(sequence) == 2)
        .having(orm::min(sequence) == 8).having(orm::max(sequence) == 9)
        .project(orm::as(orm::count_distinct(&Account::score), &RowCount::n)).one(tx);
    check_equal(matched->n, INT64_C(1));
    const auto unmatched = db.from<Account>().left_join(&Account::id, &Entry::account)
        .group_by(&Account::id).having(orm::count_distinct(sequence) == 0)
        .project(orm::as(&Account::id, &Points::total)).one(tx);
    check_equal(unmatched->total, 3);
    tx.rollback();
    {
      auto rows = db.from<Entry>().where(orm::field(&Entry::account) == 99)
          .project(orm::as(orm::count(), &RowCount::n)).open();
      RowCount result{42};
      check_equal(rows.next(result).kind, CFLOW_STEP_VALUE);
      check_equal(result.n, INT64_C(0));
      check_equal(rows.next(result).kind, CFLOW_STEP_DONE);
    }
    auto rows = db.from<Entry>().having(orm::count() > 4)
        .project(orm::as(orm::count(), &RowCount::n)).open();
    RowCount result{};
    check_equal(rows.next(result).kind, CFLOW_STEP_DONE);
  }

  it("compares HAVING at both sides of the threshold after grouping by two members") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    // Only the pair gives three groups with sizes 1, 2 and 3.
    execute(db.raw("insert into entries values(8,1),(9,1),(9,1),(8,2),(8,2),(8,2)").execute());
    const auto expect = [&](auto filter, std::initializer_list<int64_t> expected) {
      auto rows = db.from<Entry>().group_by(&Entry::account).group_by(&Entry::sequence)
          .having(filter).project(orm::as(orm::count(), &RowCount::n)).open();
      std::vector<int64_t> actual;
      RowCount row{};
      for (std::size_t i = 0; i < expected.size(); ++i) {
        check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
        actual.push_back(row.n);
      }
      check_equal(rows.next(row).kind, CFLOW_STEP_DONE);
      std::sort(actual.begin(), actual.end());
      check_true(actual == std::vector<int64_t>(expected));
    };
    const auto n = orm::count();
    expect(n == 2, {2});
    expect(n != 2, {1, 3});
    expect(n < 2, {1});
    expect(n <= 2, {1, 2});
    expect(n > 2, {3});
    expect(n >= 2, {2, 3});
    expect(orm::sum(&Entry::sequence) == 18, {2});
  }

  it("rejects invalid grouping before execution and preserves the original clauses") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("insert into entries values(8,1),(9,1),(10,2)").execute());
    auto source = db.from<Entry>().group_by(&Entry::account).having(orm::count() >= 2);
    bool failed = false;
    try { source.group_by(&Entry::account); }
    catch (const orm::status_error &e) { failed = e.status() == ORM_STATUS_INVALID_ARGUMENT; }
    check_true(failed);
    failed = false;
    try { (void)std::move(source).project(orm::as(&Entry::sequence, &Points::total)); }
    catch (const orm::status_error &e) { failed = e.status() == ORM_STATUS_INVALID_ARGUMENT; }
    check_true(failed);
    auto rows = std::move(source).project(orm::as(&Entry::account, &Points::total)).open();
    Points t{};
    check_equal(rows.next(t).kind, CFLOW_STEP_VALUE);
    check_equal(t.total, 1);
    check_equal(rows.next(t).kind, CFLOW_STEP_DONE);
    failed = false;
    try { (void)(orm::count() >= UINT64_MAX); }
    catch (const orm::status_error &e) { failed = e.status() == ORM_STATUS_OUT_OF_RANGE; }
    check_true(failed);
  }

  it("pages a composite key within one parent even when an earlier row is inserted") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    execute(db.raw("insert into accounts(account_id,tenant,code,points) "
                   "values(-201,201,1,10),(-202,202,1,10)").execute());
    for (const auto &entry : {Entry{10,-201}, Entry{20,-201}, Entry{30,-201}, Entry{30,-202}})
      execute(db.insert(entry).execute());
    const auto entries = [&](int account) {
      return db.select<Entry>().where(orm::field(&Entry::account) == account)
          .order_by(&Entry::sequence, ORM_ORDER_ASCENDING).limit(2);
    };
    orm::session reader(db);
    const auto first = reader.load(entries(-201));
    check_equal(first.size(), std::size_t{2});
    check_equal(first.at(0)->sequence, 10);
    check_equal(first.at(1)->sequence, 20);
    const auto after = first.at(1)->sequence;
    execute(db.insert(Entry{5,-201}).execute());
    const auto next = reader.load(entries(-201).where(orm::field(&Entry::sequence) > after));
    check_equal(next.size(), std::size_t{1});
    check_equal(next.at(0)->sequence, 30);
    const auto shifted = reader.load(entries(-201).offset(2));
    check_equal(shifted.size(), std::size_t{2});
    check_true(shifted.at(0) == first.at(1));
    check_true(shifted.at(1) == next.at(0));
    const auto reversed = reader.load(entries(-201).order_by(&Entry::sequence, ORM_ORDER_DESCENDING));
    check_equal(reversed.size(), std::size_t{2});
    check_equal(reversed.at(0)->sequence, 30);
    check_equal(reversed.at(1)->sequence, 20);
    check_true(reader.load(entries(-201).limit(0)).empty());
    reader.discard();
    execute(db.raw("delete from entries where account in (-201,-202)").execute());
    execute(db.remove<Account>(-201).execute());
    execute(db.remove<Account>(-202).execute());
  }

  it("keeps nested filters across three sources grouped during keyset and offset pagination") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer primary key, points integer)").execute());
    execute(db.raw("create table entries(sequence integer primary key, account integer)").execute());
    execute(db.raw("create table attachments(account integer unique, label text)").execute());
    execute(db.raw("insert into accounts values(1,100),(2,80),(3,10),(4,100),(5,10)").execute());
    execute(db.raw("insert into entries values(10,1),(20,2),(30,3),(40,4),(50,5),(60,6)").execute());
    execute(db.raw("insert into attachments values(1,'red'),(2,'blue'),(3,'blue')").execute());
    const auto sequence = orm::field(&Entry::sequence);
    const auto label = orm::field(&Attachment::label);
    const auto score = orm::field(&Account::score);
    const auto join = [&] {
      return db.from<Entry>().inner_join(&Entry::account, &Account::id)
          .left_join(&Account::id, &Attachment::account);
    };
    const auto matches = (sequence.in({10, 20, 30}) && score.between(70, 100)) ||
                         label.in({"blue", "green"});
    auto tx = db.begin();
    check_equal(join().where(matches).count(tx), INT64_C(3));
    const auto kept = join().where(matches).where(sequence.not_in({10, 30}))
        .project(orm::as(&Entry::sequence, &Points::total)).one(tx);
    check_equal(kept->total, 20);
    check_equal(join().where(label.not_in({"blue"}) || label.is_null())
        .where(score.not_between(10, 80)).count(tx), INT64_C(2));
    tx.rollback();
    const auto preferred = (orm::field(&Account::score) >= 80) &&
                           ((label == std::string("blue")) || label.is_null());
    const auto filter = (sequence == 10) || preferred ||
        ((orm::field(&Entry::account) == 3) && (orm::field(&Attachment::account) == 3));
    const auto page = [&](int after, std::uint64_t offset) {
      return join().where(filter).where(sequence > after)
          .order_by(&Entry::sequence, ORM_ORDER_ASCENDING).limit(2).offset(offset)
          .project(orm::as(&Entry::sequence, &Points::total)).open();
    };
    Points row{};
    {
      auto first = page(10, 0);
      check_equal(first.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.total, 20);
      check_equal(first.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.total, 30);
      check_equal(first.next(row).kind, CFLOW_STEP_DONE);
    }
    {
      auto second = page(30, 0);
      check_equal(second.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.total, 40);
      check_equal(second.next(row).kind, CFLOW_STEP_DONE);
    }
    auto offset = page(10, 2);
    check_equal(offset.next(row).kind, CFLOW_STEP_VALUE);
    check_equal(row.total, 40);
    check_equal(offset.next(row).kind, CFLOW_STEP_DONE);
  }

  it("restores a joined query and its parameter budget after a mixed filter fails") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database().max_parameter_bytes(4));
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("create table attachments(account integer, label text)").execute());
    execute(db.raw("insert into entries values(1,1),(2,2),(3,3)").execute());
    execute(db.raw("insert into attachments values(1,'blue'),(2,'blue'),(3,'red')").execute());
    const auto label = orm::field(&Attachment::label);
    const auto sequence = orm::field(&Entry::sequence);
    auto query = db.from<Entry>().inner_join(&Entry::account, &Attachment::account)
        .where(sequence > 1);
    check_equal(association_status([&] {
      query.where(label.in({"red", "blue"}));
    }), ORM_STATUS_LIMIT_EXCEEDED);
    check_equal(association_status([&] {
      query.where(((label == "red") && (sequence == 3)) || (label == "blue"));
    }), ORM_STATUS_LIMIT_EXCEEDED);
    query.where((sequence == 1) || (label == std::string("blue")));
    auto rows = std::move(query).project(orm::as(&Entry::sequence, &Points::total)).open();
    Points result{};
    check_equal(rows.next(result).kind, CFLOW_STEP_VALUE);
    check_equal(result.total, 2);
    check_equal(rows.next(result).kind, CFLOW_STEP_DONE);
  }

  it("projects a joined transaction into a standalone reflected DTO with owned text") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer, points integer)").execute());
    execute(db.raw("create table entries(sequence integer, account integer)").execute());
    execute(db.raw("create table attachments(account integer, label text)").execute());
    execute(db.raw("insert into accounts values(1,40),(2,12),(3,9)").execute());
    execute(db.raw("insert into entries values(90,1),(80,2),(70,2),(60,3),(50,4)").execute());
    execute(db.raw("insert into attachments values(1,'one'),(2,'two')").execute());
    auto tx = db.begin();
    EntrySummary result{};
    {
      auto rows = db.from<Entry>()
          .inner_join(&Entry::account, &Account::id)
          .left_join(&Account::id, &Attachment::account)
          .where((orm::field(&Account::score) == 40) || (orm::field(&Account::score) == 12))
          .where(orm::field(&Entry::account) > 0)
          .order_by(&Entry::sequence, ORM_ORDER_DESCENDING).limit(1).offset(1)
          .project(orm::as(&Attachment::label, &EntrySummary::title),
                   orm::as(&Account::score, &EntrySummary::score),
                   orm::as(&Entry::sequence, &EntrySummary::sequence),
                   orm::as(&Account::id, &EntrySummary::accountId)).open(tx);
      check_equal(rows.next(result).kind, CFLOW_STEP_VALUE);
      EntrySummary extra{};
      check_equal(rows.next(extra).kind, CFLOW_STEP_DONE);
    }
    tx.rollback();
    check_equal(result.accountId, 2);
    check_equal(result.sequence, 80);
    check_equal(result.score, 12);
    check_equal(result.title, "two");
    cmeta_data_value_destroy(&orm::row_data<EntrySummary>(), &result);
    auto rows = db.from<Entry>().left_join(&Entry::account, &Account::id)
        .where(orm::field(&Entry::account) == 4)
        .project(orm::as(&Account::score, &Points::total)).open();
    Points value{};
    check_equal(rows.next(value).kind, CFLOW_STEP_ERROR);
  }

  it("rejects partial and duplicate DTO fields without consuming the relation") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer, points integer)").execute());
    execute(db.raw("insert into accounts values(2,42)").execute());
    auto source = db.from<Account>();
    const auto id = orm::as(&Account::id, &Entry::account);
    bool failed = false;
    try { (void)std::move(source).project(id); }
    catch (const orm::status_error &e) { failed = e.status() == ORM_STATUS_INVALID_ARGUMENT; }
    check_true(failed);
    failed = false;
    try { (void)std::move(source).project(id, id); }
    catch (const orm::status_error &e) { failed = e.status() == ORM_STATUS_INVALID_ARGUMENT; }
    check_true(failed);
    auto rows = std::move(source).project(orm::as(&Account::score, &Points::total)).open();
    Points value{};
    check_equal(rows.next(value).kind, CFLOW_STEP_VALUE);
    check_equal(value.total, 42);
  }

  it("opens dbtools DDL and uses generated keys, renamed columns and declared composite order") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(schema_database());
    check_true(orm::sqlite_schema_diff<Account>(db).empty());
    check_true(orm::sqlite_schema_diff<Entry>(db).empty());
    check_true(orm::sqlite_schema_diff<Attachment>(db).empty());
    check_true(orm::sqlite_schema_diff<Transfer>(db).empty());
    check_true(orm::sqlite_schema_diff<Receipt>(db).empty());
    check_true(orm::sqlite_schema_diff<Bookmark>(db).empty());
    execute(db.insert(Account{789, 11, 23, 5}).execute());
    execute(db.patch<Account>(1).set(&Account::score, 8).execute());
    {
      auto rows = db.select<Account>().where(orm::field(&Account::score) == 8).open();
      Account row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.id, 1);
      check_equal(row.score, 8);
    }
    execute(db.insert(Entry{37, 1}).execute());
    {
      auto rows = db.select<Entry>().where_key(1, 37).open();
      Entry row{};
      check_equal(rows.next(row).kind, CFLOW_STEP_VALUE);
      check_equal(row.sequence, 37);
      check_equal(row.account, 1);
    }
    check_true(rejected(db.insert(Account{0, 11, 23, 9}).execute(), "UNIQUE constraint"));
    check_true(rejected(db.insert(Account{0, 11, 24, -1}).execute(), "CHECK constraint"));
    check_true(rejected(db.insert(Entry{42, 999}).execute(), "FOREIGN KEY constraint"));
    {
      char text[] = {'a', '\0', 'b'};
      unsigned char bytes[] = {0, 255, 42};
      const Attachment source{1, {text, sizeof(text)}, {bytes, sizeof(bytes)}};
      auto insert = db.insert(source);
      text[0] = 'x';
      bytes[1] = 0;
      execute(std::move(insert).execute());
    }
    Attachment attachment{};
    {
      const auto matches = [] {
        const unsigned char bytes[] = {0, 255, 42};
        return (orm::field(&Attachment::label) == std::string("a\0b", 3)) &&
               (orm::field(&Attachment::payload) == orm_blob_t{bytes, sizeof(bytes)});
      }();
      auto rows = db.select<Attachment>().where(matches).open();
      check_equal(rows.next(attachment).kind, CFLOW_STEP_VALUE);
    }
    check_equal(attachment.label.size, std::size_t{3});
    check_equal(attachment.payload.size, std::size_t{3});
    check_true(attachment.label.size == 3 && attachment.label.data &&
               std::memcmp(attachment.label.data, "a\0b", 3) == 0);
    check_true(attachment.payload.size == 3 && attachment.payload.data &&
               attachment.payload.data[1] == 255);
    check_true(rejected(db.insert(attachment).execute(), "UNIQUE constraint"));
    cmeta_data_value_destroy(&orm::row_data<Attachment>(), &attachment);
    execute(db.remove<Entry>(1, 37).execute());
    execute(db.remove<Account>(1).execute());
    auto rows = db.select<Attachment>().open();
    check_equal(rows.next(attachment).kind, CFLOW_STEP_DONE);
  }

  it("rejects invalid byte inputs before copying and detects changed unique and delete policies") {
    bool failed = false;
    try { (void)(orm::field(&Attachment::payload) == orm_blob_t{nullptr, 3}); }
    catch (const orm::status_error &e) { failed = e.status() == ORM_STATUS_INVALID_ARGUMENT; }
    check_true(failed);
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table attachments(account integer not null, label text not null,"
                   " payload blob not null, foreign key(account) references accounts(account_id))").execute());
    const auto diff = orm::sqlite_schema_diff<Attachment>(db);
    check_true(contains(diff, schema_issue::missing_index, "label"));
    check_true(contains(diff, schema_issue::missing_foreign_key, "accounts"));
    check_true(contains(diff, schema_issue::extra_foreign_key, "accounts"));
  }

  it("distinguishes a missing table, drift and a metadata read error") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    auto diff = orm::sqlite_schema_diff<Account>(db);
    check_equal(diff.size(), std::size_t{1});
    check_true(contains(diff, schema_issue::missing_table, "accounts"));
    execute(db.raw("create table accounts(account_id integer not null, tenant integer not null,"
                   " code text, extra integer)").execute());
    execute(db.raw("create unique index accounts_identity on accounts(code, tenant)").execute());
    execute(db.raw("create index unexpected on accounts(extra)").execute());
    diff = orm::sqlite_schema_diff<Account>(db);
    check_true(contains(diff, schema_issue::primary_key, "account_id"));
    check_true(contains(diff, schema_issue::column_type, "code"));
    check_true(contains(diff, schema_issue::nullability, "code"));
    check_true(contains(diff, schema_issue::extra_column, "extra"));
    check_true(contains(diff, schema_issue::missing_column, "points"));
    check_true(contains(diff, schema_issue::missing_index, "accounts_score"));
    check_true(contains(diff, schema_issue::index_definition, "accounts_identity"));
    check_true(contains(diff, schema_issue::extra_index, "unexpected"));
    db.close();
    bool failed = false;
    try { (void)orm::sqlite_schema_diff<Account>(db); }
    catch (const orm::status_error &e) { failed = e.status() == ORM_STATUS_INVALID_STATE; }
    check_true(failed);
    check_true(contains(diff, schema_issue::extra_column, "extra"));
  }

  it("checks foreign keys and primary key order and propagates result limits") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table entries(sequence integer not null, account integer not null,"
                   " primary key(sequence, account))").execute());
    auto diff = orm::sqlite_schema_diff<Entry>(db);
    check_true(contains(diff, schema_issue::primary_key, "account"));
    check_true(contains(diff, schema_issue::primary_key, "sequence"));
    check_true(contains(diff, schema_issue::missing_foreign_key, "accounts"));
    auto limited = owner.connect(schema_database().max_result_rows(1));
    bool failed = false;
    try { (void)orm::sqlite_schema_diff<Account>(limited); }
    catch (const orm::status_error &e) { failed = e.status() == ORM_STATUS_LIMIT_EXCEEDED; }
    check_true(failed);
  }

  it("flags generated columns, partial indexes and a missing uniqueness guarantee") {
    auto owner = sqlite_runtime();
    auto db = owner.connect(memory_database());
    execute(db.raw("create table accounts(account_id integer not null primary key autoincrement,"
                   " tenant integer not null, code integer not null,"
                   " points integer generated always as (code + 1) stored)").execute());
    execute(db.raw("create index accounts_score on accounts(points) where points>0").execute());
    execute(db.raw("create index accounts_identity on accounts(tenant,code)").execute());
    const auto diff = orm::sqlite_schema_diff<Account>(db);
    check_equal(diff.size(), std::size_t{3});
    check_true(contains(diff, schema_issue::generated_column, "points"));
    check_true(contains(diff, schema_issue::index_definition, "accounts_score"));
    check_true(contains(diff, schema_issue::index_definition, "accounts_identity"));
  }
}
