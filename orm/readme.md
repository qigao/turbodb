# TurboDB ORM

TurboDB's primary application API is C++17. Depend on `orm_cpp` and include
`<orm.hpp>` for mapped queries, typed predicates and RAII connections.
The [checkout example](examples/checkout.cpp) uses a generated model and a
session to commit an order. For C applications and language bindings, see
the [C API](#c-api).

## C++ application API

Given a handwritten mapped `User` with a writable text member `name` and an integer key `id`,
a caller can use ordinary strings, member pointers and typed results.

```cpp
auto find_user(orm::connection &db, std::string_view name) {
  return db.select<User>().where(&User::name, name).first();
}

auto rename_user(orm::connection &db, int id, std::string_view name) {
  return db.patch<User>(id).set(&User::name, name).affected();
}
```

`find_user(db, "Alice")` returns an owning row handle or an empty handle.
`rename_user(db, 7, "Bob")` returns the affected row count. Both functions
propagate errors. See [model mapping](#model-mapping-and-crud) to declare
a model and [text parameters](#text-parameters-and-sql-null) for lifetimes.

C++ overloads and templates resolve member types and query operations at
compile time. The runtime selects a driver through its C operation table
when opening a connection. A new C++ query expression can compose existing
plan operations without adding a C entry point. Driver-specific behavior
stays behind the shared [driver contract](#plugin-architecture-and-ownership).

### Choosing an API

Start with the object that should own the rows. For a large scan use a
Publisher. For a group of related edits use one short-lived editing scope.

| Caller intent | Entry point | Ownership and execution |
| --- | --- | --- |
| Read one record or DTO | [`first()` or `one()`](#synchronous-reads) | A move-only handle owns one decoded row or is empty |
| Check a page or count matches | [`exists()` or `count()`](#synchronous-reads) | Probe one decoded row or request one SQL count |
| Filter and sort rows | [`where(key, value)` and `order_by(key)`](#filtering-and-ordering) | Match by equality and sort ascending by default |
| Read SQL or an explicit column list | [`first<Row>()`, `one<Row>()` or `exists<Row>()`](#explicit-queries) | Decode the bound row using the returned column labels |
| Run a command by table name or SQL | [`affected()`](#explicit-queries) | Execute immediately and return the driver count |
| Update or delete by table name | [`where(...)` or `all_rows()`](#update-and-delete-scope) | Choose a filter or explicitly target every row before executing |
| Stream whole records | [`db.select<Row>()`](#model-mapping-and-crud) | Each value step transfers one row to the caller |
| Stream a DTO or aggregate | [`db.from<Row>().project(...)`](#projection-and-joins) | CFlow delivers the projected type, without tracking it |
| Read one relationship in batches | [`orm::has_many` or `orm::belongs_to`](#batch-associations) | The synchronous result owns decoded rows and lends const pointers |
| Apply one write | [`db.insert`, `update`, `remove` or `patch`](#member-predicates-and-partial-updates) | `affected()` executes immediately. `execute()` opens a Publisher |
| Stage a range of inserts | [`work.insert_many(rows)`](#unit-of-work-and-change-tracking) | One command per input, one transaction at commit |
| Edit caller-owned rows together | [`orm::unit_of_work`](#unit-of-work-and-change-tracking) | Borrows stable lvalues, owns original values, writes on commit |
| Edit shared entities reached through several queries | [`orm::session`](#session-and-identity-map) | Owns rows, reuses their identities and commits through its unit of work |

Explicit queries and commands accept a caller-owned transaction. The two
editing scopes start their own transaction only when they have work to
commit. Choose explicit commands when reads and writes must share the
same transaction from the first query.

### Query syntax coverage

Use this table to choose a C++17 builder before writing SQL. The
[query API](include/orm/orm.hpp), [member predicates](include/orm/orm_predicate.hpp)
and [projection API](include/orm/orm_projection.hpp) define the available expressions.

| SQL operation | Structured C++ syntax | Boundary |
| --- | --- | --- |
| SELECT | `select<Row>()`, `select("items").column("id")` or `.all()` | [DTO projections](#projection-and-joins) use `from<Row>().project(orm::as(...), ...)`. Supply every destination member once. |
| WHERE | `where(&Row::id, 7)`, `where("id", orm::compare::gt, 7)` or `where(predicate)` | [Named filters](#filtering-and-ordering) use CMeta member names on a model and physical columns on a table. Use typed members in `from` and JOIN queries. |
| IN, NOT IN, BETWEEN, NOT BETWEEN | [`field.in(values)`, `not_in`, `between` and `not_between`](#membership-and-intervals) | Lists must be nonempty. Intervals include both endpoints. Each value is a bound parameter. |
| AND, OR, NULL and patterns | Combine [member comparisons](#member-predicates-and-partial-updates) with `&&` and `\|\|`. Fields support `is_null()` and `is_not_null()`. Text also supports `like` and `not_like`. | Repeated `where` calls use AND. Grouped expressions apply to SELECT. Table-name UPDATE and DELETE take named filters and key parts. |
| DISTINCT | `distinct()` on a table, model or relation | Deduplicate the final projected tuple. Every order key must be projected. |
| ORDER BY, LIMIT, OFFSET | `order_by(score, orm::order::desc).then_by(id).limit(20).offset(40)` | `order_by` replaces the list. Each `then_by` appends a tie breaker. Use a unique combination for [pagination](#pagination). |
| JOIN | `inner_join(left, right)`, `left_join(left, right)` | Chain multiple tables. Each ON clause compares one pair of members for equality. [Association loaders](#batch-associations) also handle composite foreign keys in separate queries. |
| GROUP BY, HAVING | Repeat `group_by(member)` and `having(condition)` before `project` | [Aggregates](#aggregates-group-by-and-having) include `count()`, `count(member)`, `count_distinct(member)`, `min`, `max`, `sum` and `avg`. HAVING supports six numeric comparisons joined by AND. |
| Single-row reads and counts | `first()`, `one()`, `exists()` and `from<Row>().count()` | [`exists()`](#synchronous-reads) decodes a first row. SQL `count()` requires an ungrouped, unordered, unpaged relation without DISTINCT. Use `orm::count()` in a grouped projection. |
| INSERT, UPDATE, DELETE | [Model CRUD](#model-mapping-and-crud), `patch<Row>(key).expect(...).set(...)`, or [table-name commands](#update-and-delete-scope) | Models use keys for updates and deletes. Table-name writes need a filter or `all_rows()`. `insert_many` stages individual inserts in one transaction. |
| Relative UPDATE | [`increment`, `decrement` and `patch.where`](#guarded-arithmetic-updates) | Add or subtract a positive amount from the stored value. Each target can appear once. |
| Transactions | `begin()`, `commit()`, `rollback()` and transaction-aware terminals | [Savepoint operations](include/orm/orm.h) are available through the C API on supported drivers. |

With the [`person_row` mapping](#model-mapping-and-crud), an inclusive
interval and a fixed pair of alternatives use ordinary bound values.

```cpp
const auto id = orm::field(&person_row::id);
const auto score = orm::field(&person_row::score);
auto rows = db.select<person_row>()
    .where(score.between(60, 90))
    .where(id.in({7, 11}))
    .order_by(&person_row::id).open();
```

Use [parameterized SQL](#explicit-queries) for distinct counts over tuples,
text MIN/MAX, table aliases, self joins, compound ON conditions, subqueries,
CTEs, set operations, window functions or SET expressions involving several columns. Support for
[upserts and RETURNING](#generated-keys-and-upserts) depends on the backend.
Bind values separately and keep SQL identifiers in application-controlled SQL.

The [SQLite model tests](tests/flow/sqlite/orm_cpp_model_test.cpp) exercise
the six scalar comparisons, membership, intervals, both patterns and both NULL checks.
They page distinct pairs with a two-column sort and read a raw CTE with
`row_number()`, IN and BETWEEN into a reflected row. The
[MessagePlan tests](tests/flow/sqlite/orm_cpp_message_test.cpp) compare
COUNT(DISTINCT), MIN and MAX with parameterized SQL on empty, all-NULL and
mixed inputs. The [schema tests](tests/flow/sqlite/orm_cpp_schema_test.cpp) cover two-key
grouping, all six HAVING comparisons and mixed-table predicates. The
[SQLite and PostgreSQL](tests/flow/orm_sql_render_test.c) and
[MySQL](backends/tests/mysql/orm_mysql_dialect_test.c) renderer tests
check SQL text and bound parameter order locally. Live server tests have
separate [build and test instructions](#build-and-test).

### Headers and model declarations

For a handwritten model, start with `<orm.hpp>`. It includes member
predicates, projections, aggregate expressions and the CFlow wrapper.
Use `select<Row>()` for a mapped row and `from<Row>()` to choose the output
columns. A projection-only DTO needs a row binding and no table mapping.
Use the same `orm::field` expressions in either query.

| Additional header | When to include it |
| --- | --- |
| `<orm_unit_of_work.hpp>` | Track caller-owned records or stage a batch |
| `<orm_session.hpp>` | Load and edit shared entities. Includes the unit of work and associations |
| `<orm_message.hpp>` | Declare DataBind MessagePlan types with validation, defaults and presence flags |
| Generated `name.orm.hpp` | Apply the generated SQLite mapping after making native types visible. Includes schema comparison and batch associations |

Keep one definition of each row binding. In a single source file,
`cmeta_reflect_value` and `ORM_BIND_ROW` suffice for a handwritten DTO.
For a shared type put `ORM_DECLARE_ROW` beside its declaration and keep
`ORM_BIND_ROW` in one source file. For generated tables use the existing
[native table hooks](#databind-schema-and-generated-models) or
[MessagePlan table hooks](#messageplan-models) to bind the whole schema.
Projection-only messages still need explicit bindings because the table
list excludes them. The [checkout example](examples/checkout.cpp) uses
the generated names, keys and associations without repeating the mapping.

### Run a SQLite checkout

The [checkout example](examples/checkout.cpp) buys two products, saves their
quoted prices and prints a receipt. The [schema](examples/checkout.schema)
defines the stock column, a composite order-line key, a foreign key, checks
and two starting inventories. [Slate](examples/module.json) runs the SDK's
`salts-idlc` to generate the native rows, SQLite DDL and ORM mapping.

Run from the repository root on Windows x64 with the LLVM MinGW SDK.

```sh
slate build --preset tests-mingw --target orm_checkout_example
slate test --preset tests-mingw --label local --filter orm_checkout
```

The [test](tests/flow/sqlite/checkout_test.py) uses `dbtools` to apply the DDL
to a fresh temporary database. It checks the receipt total of 3850 cents and
remaining stock of 8 and 5. Repeating order 1001 must fail on the composite
key and roll back both stock changes. The test also checks insufficient stock.

For a standalone run, set `ORM_SQLITE_PLUGIN` to the absolute SQLite plugin
path and `ORM_SCHEMA_DB` to a new database path. Apply
`orm-checkout/checkout.sqlite.sql` from the build directory with
[`dbtools schema apply`](../dbtools/readme.md), then run `orm_checkout_example`
without arguments. It writes to that database and exits nonzero on failure.
The receipt uses a new session after commit, so a receipt error leaves the
order committed. The stock updates check the original inventory. The price
on each order line is the price read when the cart was loaded.

### Reflected row contract

Declare a complete, writable `cmeta_reflect_value` and use `ORM_BIND_ROW(Type)`
at global scope in **one source file** after the reflection declaration.
For a shared row type, put `ORM_DECLARE_ROW(Type)` in the common header after
the type definition, before any query using it. CMeta emits local descriptors
in each translation unit. The single binding lets `orm::row_data<Type>()`
return a reference to one immutable descriptor for all callers.

The binding derives the CFlow output type from the CMeta storage type.
It delegates copy, move and destruction to the declared field lifecycles.
This preserves owned fields such as `tstr`. Treating all trivial C++ records as byte-copyable would
duplicate ownership. Read-only `cmeta_reflect_data` views cannot receive rows.

Each synchronous, transactional or asynchronous open checks the row before
opening the cursor. Failure leaves the query with its caller. A successful
open moves the query into the Publisher. A single consumer supplies empty
storage to `next`. Each VALUE or VALUE_AND_DONE transfers one live row to
that consumer. Release owned fields with `cmeta_data_value_destroy` before
reusing the slot. WAIT, ERROR and DONE deliver no value. Via `pipe()`, CFlow
owns each slot and the subscriber borrows it only for the callback.
Keep the descriptor provider loaded until the last row and subscription
are destroyed. Cancellation and subscription close follow the existing
[single-owner protocol](stream-async.md).

### Storing configuration and pipelines

`config::option` and all `max_*` setters follow the same ownership rule as
`flow::filter`, `map` and `take`. A named receiver is updated in place and
returns a reference to itself. A temporary or explicitly moved receiver
returns an owning value. Store a chain by value to use it in a later
statement.

```cpp
auto cfg = orm::config("sqlite").option("filename", ":memory:").max_result_rows(25);
cfg.max_predicates(8);

// rows is an open typed Publisher. The caller supplies the scheduler and sink.
auto pipeline = std::move(rows).pipe().take(5);
auto run = pipeline.subscribe(scheduler, sink);
```

The configuration owns the option strings. The pipeline owns the graph
and Publisher. Moving a pipeline preserves the graph addresses. Successful
subscription transfers ownership to `run`. Keep the scheduler, subscriber
state and descriptor providers alive until close. See the
[stored filter and map test](tests/flow/sqlite/orm_cpp_flow_test.cpp).

Replacing `auto &` with `auto` is required for a result built on a temporary.
Taking a pointer to one of these overloaded methods requires choosing its
ref-qualified signature. Rebuild C++ callers together. Code supporting the
earlier headers can name the config or pipeline first, then call its
mutators on separate lines. The C ABI is unchanged.

### Error handling

| Boundary | How to observe a failure |
| --- | --- |
| Mapping, query construction, ORM admission, transaction control and SQL `count()` | Catch `orm::status_error` and inspect `status()` for the C status code |
| Reading or executing a synchronous Publisher via `first`, `one`, `exists` or `affected` | A failed step throws `orm::flow_error`. The exception copies the diagnostic |
| Manual `next(row)` | Inspect `step.kind` and copy `step.error` on `CFLOW_STEP_ERROR` before destroying the Publisher |
| Building a pipeline or subscribing | Catch `orm::flow_error` |
| A running subscription | Inspect the request result, subscriber callbacks and `subscription.status()`. Copy a borrowed `error()` before closing or replacing its owner |

Use `what()` for diagnostics. A step error carries text and does not
promise a recoverable ORM status code. For `one()` a cardinality violation
raises `orm::status_error` with `ORM_STATUS_CONSTRAINT`, distinct from a
failed read. See [synchronous reads](#synchronous-reads).

### Connecting and reading

`orm::runtime` owns one C runtime reference. Its default constructor uses
`orm_runtime_config_init`. The explicit constructor accepts an initialized
`orm_runtime_config_t`. Keep any cleanup callback context alive through final
release. `load_driver(id, absolute_path)` registers one matching module.
`connect(config)` returns a move-only connection with its own plugin lease.
Admission errors throw `orm::status_error` with the C status. Checked
`close()` can report `ORM_STATUS_BUSY` while dependents exist. Destruction
releases the reference. `native_handle()` borrows the underlying runtime.

The Slate target `orm_cpp` provides the runtime and its public CSerde header
dependency. The shared SDK requires explicit module loading. The older
`connection(config)` delegates to `orm_connect`, which has no built-in driver
in the shared library. A custom `connection(config, connector)` callback
borrows the native configuration during the call. It must return one live
connection on success. An empty successful result raises
`ORM_STATUS_INTERNAL_ERROR` immediately. On failure the wrapper preserves the
returned status and uses the connector's diagnostic when provided. With no
diagnostic it uses `orm_status_message(status)`.

```cpp
#include <orm.hpp>

struct person_row { int id; long score; };
cmeta_reflect_value(person_row, "app.PersonScore",
    cmeta_field(int, id)
    cmeta_field(long, score)
);
ORM_BIND_ROW(person_row);

long read_score(std::string_view sqlite_module, std::string_view filename, int id) {
  orm::runtime runtime;
  runtime.load_driver("sqlite", sqlite_module);
  auto db = runtime.connect(orm::config("sqlite").option("filename", filename));
  const auto row = db.raw("select id, score from person where id = ? limit 1")
      .bind(id).first<person_row>();
  if (!row) throw std::out_of_range("person missing");
  return row->score;
}
```

Temporary query chains return an owning query. Code that took a reference
to a temporary builder should store the query by value. For a named query use
`std::move(q).open<Row>()`, `std::move(q).open<Row>(tx)`,
`std::move(q).open_async<Row>(async_config)` or `std::move(q).execute()`.
Use `orm_blob_t{data, length}` or `orm_blob(data, length)` for binary values
in `set`, `where` and `bind`. The query copies the payload on success.
Bare byte pointers are rejected at compile time.

### Filtering and ordering

`where(key, value)` adds an equality condition. Successive calls combine
with AND. `order_by(key)` sorts ascending, as does `order_by(key, orm::order::asc)`.
Use `orm::order::desc` for descending order. Each successful `order_by`
replaces the complete sort list. Append keys with `then_by(key, direction)`.
It takes the same keys as `order_by` and defaults to ascending order.

| Builder | Key | Example |
| --- | --- | --- |
| `db.select("people")` | Physical column name | `.where("points", orm::compare::gt, 10).order_by("person_id")` |
| `db.select<User>()` | C++ member pointer or CMeta member name | `.where(&User::name, name).order_by("id", orm::order::desc)` |
| `db.from<User>()`, including joins | Member pointer from a source already in the query | `.where(&User::name, name).order_by(&User::id)` |

For example, with the [checkout schema](examples/checkout.schema), list
each product and price combination across orders once. Repeated purchases
at the same price collapse into one result. The destination needs a
[row binding](#headers-and-model-declarations) for both fields.

```cpp
struct ProductPrice { int product; int cents; };
cmeta_reflect_value(ProductPrice, "app.ProductPrice",
    cmeta_field(int, product)
    cmeta_field(int, cents)
);
ORM_BIND_ROW(ProductPrice);

auto prices(orm::connection &db) {
  return db.from<OrderLine>().distinct()
      .order_by(&OrderLine::unit_cents, orm::order::desc)
      .then_by(&OrderLine::product_id)
      .project(orm::as(&OrderLine::product_id, &ProductPrice::product),
               orm::as(&OrderLine::unit_cents, &ProductPrice::cents)).open();
}
```

These SELECT modifiers return a reference on named builders and an owning
value on temporary chains. The query copies each physical column name.
`then_by` before `order_by`, a bad direction or use on raw SQL or a write
raises `ORM_STATUS_INVALID_STATE`. Repeating an order column (ASCII
case-insensitive) raises `ORM_STATUS_INVALID_ARGUMENT`. The list has its
own `max_columns` budget. Exceeding it raises `ORM_STATUS_LIMIT_EXCEEDED`.
A rejected key leaves the existing sort order intact.

`distinct()` is idempotent. SQL applies it to the complete output tuple
before pagination. A model selects every mapped field, so use a projection
to deduplicate a subset. Each order key must appear as an ordinary projected
source column with the same qualification, or be covered by `all()`.
An alias or an aggregate containing that column does not qualify. A mismatch
raises `ORM_STATUS_INVALID_ARGUMENT` at `project()` or, for incremental
`column()` calls, when execution starts. The database receives no extra
hidden columns that could change the distinct result.

Table-name updates and deletes also accept named filters. Use `bind` for
parameters in raw SQL. Named comparisons take `orm::compare::eq`, `ne`,
`lt`, `le`, `gt`, `ge`, `like` or `not_like`. The last two take a SQL pattern.
`where("name", nullptr)` tests IS NULL and `where("name", orm::compare::ne, nullptr)`
tests IS NOT NULL. Ordering and pattern comparisons with SQL NULL are
invalid. A named filter can report this error when rendering the query.
See [text parameters](#text-parameters-and-sql-null) for empty strings
and the lifetime of borrowed inputs.

`where(&User::name, name)` uses the same [typed predicate](#member-predicates-and-partial-updates)
as `where(orm::field(&User::name) == name)`. This keeps member type checks
and resolves mapped columns, including qualified names after a join.
Use `orm::field(&User::name).is_null()` for a member null test. Named
comparisons use the supplied value type without checking it against a C++
member type. Builders copy accepted inputs and return a reference on named
objects or an owning value on temporaries. A rejected clause throws
`orm::status_error` and leaves earlier clauses intact.

The two scoped enums prevent mixing comparisons and directions in C++.
Existing `orm_compare_t` and `orm_order_t` arguments still work.

### Explicit queries

`db.raw(sql)` and the table-name builders return a move-only `orm::query`.
Use `first<Row>()`, `one<Row>()` and `exists<Row>()` for rows and `affected()`
for commands. Each accepts an optional transaction from the same connection.
Pass a named query with `std::move`. Given the `person_row` binding above,
these operations can run in a caller-owned SQLite transaction.

```cpp
auto previous = db.select("person").column("id").column("score")
    .where("id", id).one<person_row>(tx);
auto changed = db.raw("update person set score = ? where id = ? and score = ?")
    .bind(next_score).bind(id).bind(previous->score).affected(tx);
```

The read methods require a [row binding](#headers-and-model-declarations).
They use the same canonical labels as `open<Row>()`, even when `Row` has a
table mapping. Alias physical columns in SQL or use `db.select<Row>()` to
apply the mapping. `first<Row>()` and `one<Row>()` return an owning
`orm::row_result<Row>`. `exists<Row>()` returns a Boolean after decoding
at most one row. All three follow the [cardinality and error rules](#synchronous-reads).

`affected()` returns the driver's `std::uint64_t` count, including zero.
In SQLite the [driver](backends/sqlite/backend.c) uses the change in
`sqlite3_total_changes64` for raw SQL and `sqlite3_changes64` for structured
writes. In the [trigger test](tests/flow/sqlite/orm_cpp_model_test.cpp), an
update of one row also writes an audit row. The raw update returns two and
the table-name update returns one. Use the structured update for a guard
that checks the number of directly updated rows.

The existing row and command paths check the operation kind and transaction
before execution. An open failure throws `orm::status_error` and leaves the
query handle with the caller. After a successful open, the query is consumed
even if decoding or command execution fails. The synchronous methods release
the Publisher before returning or propagating an error. Keep `open<Row>()`
for streaming and `execute()` for deferred writes. Both remain available
when reverting to earlier C++ headers.

### UPDATE and DELETE scope

For `db.update("person")` and `db.remove("person")`, specify a filter or
explicitly request every row. These examples run in a caller-owned transaction.

```cpp
auto one = db.update("person").set("score", 0).where("id", id).affected(tx);
auto reset = db.update("person").set("score", 0).all_rows().affected(tx);
auto cleared = db.remove("staging").all_rows().affected(tx);
```

`all_rows()` records intent on the query. It returns a reference for a
named query and an owning value for a temporary. Repeating it is harmless.
`all()` selects every column of a SELECT. It cannot authorize a write.

- Without a successful `where`, `where_key` or `all_rows`, `execute()` and
  `affected()` throw `orm::status_error` with `ORM_STATUS_INVALID_STATE`
  before opening a Publisher or issuing SQL. This includes a failed first
  filter or a partially copied composite key. The query is still usable.
- Filters and `all_rows()` are mutually exclusive in either order.
  Combining them, or applying `all_rows()` to SELECT, INSERT or raw SQL,
  raises `ORM_STATUS_INVALID_STATE`. A rejected clause preserves the
  previous scope, including an explicit `all_rows()`. Stop on errors and
  correct the query before executing. A valid filter can still match every row.
- Model updates, patches and removals already bind the complete key.
  Raw SQL keeps its own text and semantics. Check the affected count inside
  a transaction when the application requires a specific number of matches.

The core checks the accepted predicates while the query is reserved for
execution. This covers filters added through `native_handle()` and the
[C execution paths](#command-publisher) without duplicating filter state
in C++ or changing the driver plan.

**Migration.** Upgrading the core also rejects unfiltered structured writes
from older binaries. Review existing calls and add `all_rows()` only where
a whole-table change is intended. Calls to the new method need a core that
exports `orm_query_all_rows`. Public C layouts and existing symbols are
unchanged. Before reverting to an older core, rebuild callers without
the new symbol and check each write's intended scope in the application.
The older core permits an omitted filter.

### Guarded arithmetic updates

For the [checkout schema](examples/checkout.schema), check stock and subtract
the requested quantity in one UPDATE. The model maps `stock` to `in_stock`.
The database evaluates the condition and the subtraction against the same row.

```cpp
std::uint64_t reserve(orm::connection &db, orm::transaction &tx,
                      std::int32_t product_id, std::int32_t quantity) {
  return db.patch<Product>(product_id)
      .where(&Product::stock, orm::compare::ge, quantity)
      .decrement(&Product::stock, quantity)
      .affected(tx);
}
```

The equivalent table-name command uses physical names. Each occurrence
of `quantity` is a separate bound parameter. Assignments bind first, then
the key and any other filters, even when `where` appears first in C++.

```cpp
auto changed = db.update("products")
    .decrement("in_stock", quantity)
    .where("id", product_id)
    .where("in_stock", orm::compare::ge, quantity)
    .affected(tx);
```

```sql
UPDATE products SET in_stock = in_stock - ? WHERE id = ? AND in_stock >= ?
```

One affected row means the reservation succeeded in the transaction.
Zero means no product satisfied both conditions. If the rest of the order
depends on the reservation, stop and roll back the transaction on zero or
on error. For an increment by a positive amount, bind an upper bound of
`maximum - amount` in a `column <= ?` condition. Choose the maximum for the
stored domain, including any narrower model type. Both comparisons exclude
NULL counters. The [integer boundary test](tests/flow/sqlite/orm_cpp_model_test.cpp)
checks a counter at the signed 64-bit limit.

Both methods default to 1. For example,
`db.patch<Product>(id).increment(&Product::stock).affected()` adds one unit.

- A named builder returns a reference and a temporary returns an owning value.
  Names and operands are copied on success. A failed clause leaves the previous
  plan intact. Handle the error before executing any remaining command.
- The amount must be a positive finite number. Zero, negative values, NaN and
  infinity raise `ORM_STATUS_OUT_OF_RANGE`. C++ excludes Boolean and nonnumeric
  amounts. A patch checks the amount against the mapped field type and range,
  including the distinction between CMeta bool8 and unsigned bytes. A named
  UPDATE has no field metadata. Use a numeric target and a compatible operand.
  The database determines the result type, overflow behavior and rounding.
  Arithmetic on a NULL counter leaves it NULL.
- Combine `set`, `increment` and `decrement` on different columns. A repeated
  UPDATE target, including an ASCII case variant, raises
  `ORM_STATUS_INVALID_ARGUMENT`. Each operation costs one assignment and each
  amount costs one parameter. Table-name UPDATE still requires a filter or
  [explicit whole-table scope](#update-and-delete-scope). Other query kinds
  reject arithmetic with `ORM_STATUS_INVALID_STATE`.
- `patch.where(member, orm::compare, value)` adds an AND condition to the full
  key and any `expect` guards. Repeat it for multiple bounds on the same field.
  Each condition consumes one predicate and one parameter. Use `eq` or `ne`
  for booleans and bytes, and reserve `like` and `not_like` for text. Invalid
  field/operator combinations raise `ORM_STATUS_TYPE_ERROR`. Values must be
  non-null. The key alone scopes the patch even if a later guard fails.

Use `patch<Row>(key).expect(member, original)` to require that the stored
value still equals the original. A relative update uses the current value
that satisfies the guard. A previously loaded
[Session](#session-and-identity-map) keeps its own snapshot. The
[two-connection test](tests/flow/sqlite/orm_cpp_schema_test.cpp) starts with
10 points, adds 3 on another connection and then subtracts 4. The result
is 9. A stale Session attempting to replace the original 10 fails its
optimistic check.

**Migration and rollback.** Consolidate repeated assignments to the same
column before upgrading, including repeated plain `set` calls. Different
databases can interpret the order of repeated assignments differently.
The new headers require a core exporting `orm_query_adjust`. Install matching
drivers before using [arithmetic plans](#arithmetic-assignments).
To revert, use the parameterized SQL above with the same positive-amount check,
guards and affected-row handling. Rebuild callers against the previous headers
before restoring the previous binaries. No schema or stored data changes are required.

### Text parameters and SQL NULL

Use ordinary literals for fixed text and `std::string_view` for borrowed
SQL, names, values, keys and patterns. Existing `std::string` and Salts
`vstr` inputs work directly. The C++ API passes the pointer and byte count
to the C runtime as a `vstr`. A counted slice needs no trailing zero.
Identifiers reject embedded zero bytes. For a value containing a zero,
supply the length explicitly because a bare string stops at the first zero.

| Intended value | C++ argument |
| --- | --- |
| SQL NULL | `nullptr` or `orm_null()` |
| Empty TEXT | `""` or `std::string_view{}` |
| Three bytes including a zero | `std::string_view{"A\0B", 3}` |
| A borrowed slice | `std::string_view{data, length}` |
| Text held in a live `tstr` | `tstr_to_v(text)` |

`config` copies its driver and options. Query builders copy names, SQL and
values on success. A saved member expression copies its operands when
created. A `vstr` with a missing buffer and nonzero length raises
`orm::status_error` with `ORM_STATUS_INVALID_ARGUMENT`. A rejected binding,
assignment or filter leaves earlier ones intact.

Store owned CMeta text in a `tstr` field. Use `tstr_from_v(view)` to create
a copy and `tstr_to_v(text)` to borrow it until mutation or release. Passing
the owner directly as a query argument uses the legacy pointer conversion
and stops at the first zero. Whole-row writes read the stored length through
CMeta. Decoded fields own their bytes so rows can outlive the cursor.

For a handwritten model with an integer key and a text field, the same
`std::string_view` values work in named filters, typed predicates and guarded updates.

```cpp
struct note { int id; tstr body; };
cmeta_reflect_value(note, "app.Note",
    cmeta_field(int, id)
    cmeta_data_field(tstr, body, CMETA_TSTR_DATA_REF, CMETA_TSTR_TYPE_REF)
);
ORM_BIND_ROW(note);
template <> inline constexpr auto orm::model<note> =
    orm::table("notes", orm::key("id"));

auto matching_notes(orm::connection &db, std::string_view pattern) {
  return db.select<note>().where(orm::field(&note::body).like(pattern)).open();
}

std::uint64_t replace_body(orm::connection &db, int id,
                           std::string_view before, std::string_view after) {
  return db.patch<note>(id).expect(&note::body, before).set(&note::body, after).affected();
}
```

Call `matching_notes(db, "Alice%")` with a literal or supply a view into a
larger buffer. Named filters and raw SQL take the same views.

```cpp
const auto inserted = db.raw("insert into notes(body, tag) values (?1, ?2)")
    .bind(body).bind(tag).affected();
```

The example uses SQLite placeholders and two views, `std::string_view body`
and `std::string_view tag`. For a live `tstr` use `.bind(tstr_to_v(text))`.
`inserted` holds the affected row count. See
[backend differences](#backends) for text restrictions.

In C, use `VSTR_LIT("name")` for literals and `vstr_from_buf(data, length)`
for slices. `orm_text_v(view)` and `turbodb_text_v(view)` build
borrowed values. Keep the underlying bytes alive until the consuming API
has copied them. `orm_string_view_t` and `turbodb_string_view_t` remain
aliases of `vstr`. The C ABI and database formats are unchanged.

A null string pointer passed to
`bind`, `set` or `where` raises `ORM_STATUS_NULL_VALUE`. Older headers
converted it to empty TEXT, which could match the wrong row. Check for a
missing pointer before constructing a view, since a zero-length view already
means empty TEXT.

### Explicit row descriptors

The explicit descriptor overloads remain available. For a bound row the
descriptor must be semantically equal to the declaration. Legacy unbound
callers must supply the correct native type, lifecycle and descriptor
lifetime. The wrapper can only verify descriptor validity, size and alignment
for those types. A mismatch throws `ORM_STATUS_TYPE_ERROR` before cursor open.
Adopt the binding per type by rebuilding all translation units using that
declaration together. To roll back, restore the previous explicit descriptor
calls and their lifecycle traits. The C ABI, driver protocol and stored data
are unchanged.

### Model mapping and CRUD

For the `person_row` above, an application with a table
`people(person_id INTEGER PRIMARY KEY, points INTEGER)` can declare the
mapping in the shared row header. Put the specialization before its first
use in every translation unit. Keep `ORM_BIND_ROW(person_row)` in one source
file. The mapping borrows immutable names for the program lifetime. At
admission the plan keeps terminated copies of renamed columns for CMeta.

```cpp
template <> inline constexpr auto orm::model<person_row> = orm::table("people",
    orm::key("id", "person_id"),
    orm::column("score", "points"));

void example(orm::connection &db) {
  person_row person{7, 19};
  if (db.insert(person).affected() != 1) throw std::runtime_error("insert failed");
  const auto stored = db.select<person_row>().where_key(7).one();
  if (stored->score != person.score) throw std::runtime_error("unexpected score");
  person.score = 21;
  if (db.update(person).affected() != 1) throw std::runtime_error("update failed");
  if (db.remove<person_row>(7).affected() != 1) throw std::runtime_error("delete failed");
}
```

All reflected fields are projected. By default the column name is the member
name. Supply only the exceptions in `orm::table`. The first argument to each
rule is the CMeta field name. The second is the physical database column.
Only `column` requires the second argument.

The public mapping members `name` and `member` and the association selector
`foreign_key` are `std::string_view`. Compare names with `==` and use
`.size()` for their byte length. Callers that read `.len` from the earlier
Salts views should update those accesses and rebuild all C++ units sharing
models or builders together. To revert, restore the matching headers and
member accesses together. The C ABI and stored data stay the same.

| Rule | INSERT | UPDATE assignment | Key predicate |
| --- | --- | --- | --- |
| No rule or `column` | Yes | Yes | No |
| `key` | Yes | No | Yes |
| `generated_key` | No | No | Yes |
| `insert_only` | Yes | No | No |
| `read_only` | No | No | No |

`select<Row>()` returns a move-only `selection<Row>`. Its
[filters and ordering](#filtering-and-ordering) accept member pointers and
member names. For example, `where("score", orm::compare::gt, 10)` resolves
`score` to its mapped column.
See [pagination](#pagination) for `limit` and `offset`. Finish with a
[synchronous read](#synchronous-reads) or stream the rows through `open()`,
`open(tx)` or `open_async(config)`.
Projection names must match the metadata labels returned by the driver.
Use lowercase physical names on databases that fold unquoted names to lowercase.

`insert(row)`, `update(row)` and `remove<Row>(keys...)` return move-only
`model_command` objects. The C query plan copies the input values before the
call returns. These commands and `patch<Row>` have two execution modes.

- `affected()` and `affected(tx)` run synchronously and return the driver's
  `std::uint64_t` affected row count. Zero is a valid result. Opening
  errors throw `orm::status_error`. A failed step throws `orm::flow_error`.
  The operation consumes the command on successful open and releases the
  Publisher before returning. Use `std::move(cmd).affected()` for a named command.
- `execute()` and `execute(tx)` open a command Publisher. Only demand
  executes the write. The caller reads the count from `orm_command_result_t`.

Use a transaction from the same connection when checking the result must
precede commit. The caller controls commit and rollback. Throwing after an
autocommitted write cannot undo it. Counts follow the driver's rules, so a
zero count alone cannot explain why a change was missing.

`update` writes every writable field and uses all key fields from the input.
For a handwritten `orm::table`, `where_key` and `remove` take one value per key
in **CMeta declaration order**, independent of rule order. For example, a row declaring `tenant` before `id`
uses `db.remove<account>(tenant, id)`. The caller must declare a key enforced
as unique by the database. DataBind-generated mappings follow the explicit
`db_primary_key(order)` below. CRUD never creates or changes constraints.
Keyless models support selection and insertion. Keyed operations reject
missing, extra, null, incompatible or out-of-range integer key values.
An insert or update with no eligible assignments fails before execution.

Model key arguments pass through the same checks for `where_key`, `patch`,
`remove` and `session.find`, including cache hits and deferred deletes.
A null string pointer raises `ORM_STATUS_NULL_VALUE`. Use `""` for an
empty key and `tstr_to_v(key)` for an owned key. A pre-encoded `orm_value_t`
already has a storage kind. A zero-length TEXT value is empty text.

The model supports CMeta Boolean, signed and unsigned integer, float and
double descriptors and readable string and byte buffers, including `tstr`.
Buffers retain their explicit byte lengths. A zero-length buffer binds an
empty value. Use `from<Row>().project(...)` for a custom result record and
the explicit query API for SQL expressions. Unsupported representations fail at
mapping admission. A mapping or builder error throws `orm::status_error`.
Execution errors follow the Publisher contract.

### Boolean columns

For a reflected C++ row, declare a `bool enabled` member and use
`cmeta_data_field(bool, enabled, &cmeta_data_bool, &cmeta_type_bool)`.
The [reflected model test](tests/flow/sqlite/orm_cpp_model_test.cpp)
uses `orm::field(&flag_row::enabled) == true`.
For an IDL `bool`, the generated C member stores a byte. Its CMeta
descriptor, `salts.bool8.data`, distinguishes it from an ordinary `uint8_t`.
Both Boolean representations
bind as `ORM_VALUE_BOOLEAN`.

| Target | Accepted values on read | C++ equality operands |
| --- | --- | --- |
| Native `bool` | Boolean or signed/unsigned integer 0 or 1 | `false`, `true` |
| Generated `bool8` | Boolean or signed/unsigned integer 0 or 1 | Integer `0`, `1` |
| Ordinary `uint8_t` | Integer in range | Integer 0 through 255 |

The [typed row Publisher](src/flow/orm_row_publisher.c) resolves each SQL
label against the destination fields, including mapped column names. It
converts only integer 0 and 1 for `CMETA_DATA_BOOL` before DataBind decodes
the row. Other integers, floating-point values and strings such as `'1'`
fail Boolean binding with `CFLOW_STEP_ERROR`. SQL NULL still requires a
nullable field. Omitted optional fields keep their MessagePlan semantics.
The adapter borrows the existing row metadata and cursor slices during
decoding. It retains no row data.

SQLite returns integers for bound booleans. MySQL integer columns also
return integers. Inferring booleans in a driver would change the meaning of
ordinary numeric columns. The shared reader has the destination type, so
dynamic `orm_result_t` values keep the driver kind and PostgreSQL native
booleans pass through unchanged.

For the [generated Toggle model](tests/flow/sqlite/settings.schema), mark
the optional field present even when assigning zero.

```cpp
Toggle item{};
item.id = 1;
item.enabled = 0;
item.priority = 255;
orm::set_field_state(item, &Toggle::enabled, orm::field_state::value);
auto written = db.insert(item).affected();
Toggle_clear(&item);
auto saved = db.select<Toggle>().where(&Toggle::enabled, 0).first();
```

`written` is the affected row count. `saved` owns the first row or is empty
if none matched. Use `is_null()` to select NULL. Invalid `bool8` writes or
integer equality operands outside 0 and 1 throw `orm::status_error` with
`ORM_STATUS_OUT_OF_RANGE`. Ordering comparisons and numeric aggregates
on `bool8` fail with `ORM_STATUS_TYPE_ERROR` when the C++ builder resolves
the field. Both `count(member)` and `count_distinct(member)` accept booleans.

Rebuild the core and C++ callers together. No driver ABI or stored data
changes are needed. A rollback to the previous core restores strict native
Boolean token matching. Older model headers reject generated `bool8`
during mapping.

### Generated keys and upserts

A `generated_key` is omitted from the insert. The input record remains
unchanged. The [command result](include/orm/orm.h) and
[driver command callback](include/orm/orm_driver_ops.h) carry only the
affected row count. A count of one gives no information about the new key.

For SQLite, use a parameterized statement with an explicit conflict target
and `RETURNING` to read the key from the same write. Here the generated
`Account` model has a unique index on `(tenant, code)`. Raw queries use
the canonical CMeta row labels, so the physical columns need aliases.

```cpp
orm::publisher<Account> save_account(orm::connection &db, orm::transaction &tx,
                                     int tenant, int code, int score) {
  return db.raw("insert into accounts(tenant,code,points) values(?,?,?) "
                "on conflict(tenant,code) do update set points=excluded.points "
                "where accounts.points<>excluded.points "
                "returning account_id as id, tenant, code, points as score")
      .bind(tenant).bind(code).bind(score).open<Account>(tx);
}
```

An insert or a changed score yields one row containing the stored ID.
An unchanged score yields no row because of the update condition.
Use `.one<Account>(tx)` in place of `.open<Account>(tx)` when exactly one
row is required. It checks completion after the returned row. For this
conditional upsert, an empty result is valid. `first<Account>(tx)` and
`exists<Account>(tx)` can stop after the first row and miss a later
execution error. For an optional result that must reach completion, keep
the streaming form above.
Consume the [row Publisher](#reflected-row-contract) to completion, check
errors and destroy it before committing. Roll back on a failed read.
Receiving a key does not establish that the transaction committed.
The [SQLite regression](tests/flow/sqlite/orm_cpp_schema_test.cpp) exercises
all three outcomes and rollback against the generated schema.

Raw SQL leaves conflict handling and input validation to the caller and
database. Use SQL for the selected backend. Reusing an affected count as a
key or issuing a separate lookup by the greatest ID would give incorrect
results. Adding a portable generated-key result would require a driver
contract for key values and a conflict policy for each backend.

### Synchronous reads

Use `first()` when a missing row is expected. Use `one()` when exactly one
row must match. Both accept a temporary `select<Row>()` or `project(...)`
result. For [explicit queries](#explicit-queries), specify the bound type
on the method, as in `one<person_row>()`. Pass a named builder with `std::move`. Each call below runs a
separate query against the [accounts schema](tests/flow/sqlite/accounts.schema).

```cpp
auto latest_entry(orm::connection &db, int account) {
  return db.select<Entry>().where(&Entry::account, account)
      .order_by(&Entry::sequence, orm::order::desc).limit(1).first();
}

bool has_more_entries(orm::connection &db, int account, int last_sequence) {
  return db.select<Entry>().where(&Entry::account, account)
      .where(orm::field(&Entry::sequence) > last_sequence).limit(1).exists();
}

// Require the account to exist, even if it has no entries.
std::int64_t entry_count(orm::connection &db, orm::transaction &tx, int id) {
  const auto account = db.select<Account>().where_key(id).one(tx);
  return db.from<Entry>().where(&Entry::account, account->id).count(tx);
}
```

| Terminal | Empty result | One row | Multiple rows |
| --- | --- | --- | --- |
| `first()` | Empty handle | Owned row | First row |
| `one()` | `ORM_STATUS_CONSTRAINT` | Owned row | `ORM_STATUS_CONSTRAINT` |
| `exists()` | `false` | `true` | `true` |

The three operations preserve the query's filters, ordering, limit and
offset. For example, `limit(1).one()` cannot detect duplicates beyond the
page. To check uniqueness, omit that limit. For predictable first rows,
use a unique order. `first()` and `exists()` request at most one decoded row
from the Publisher. `exists()` therefore validates the first row, including
DataBind constraints. Use an explicit `limit(1)` to bound the SQL result.
`one()` requests a second row only if the first step was nonterminal.
A failed second read, including a result budget error, raises `orm::flow_error`.
Only a successfully decoded second row proves a duplicate.

`first()` and `one()` return `orm::row_result<Row>`. Test `if (row)` before
borrowing `row->field` or `*row` from a named handle. Empty and moved-from
handles are false and dereferencing them throws `orm::status_error` with
`ORM_STATUS_INVALID_STATE`. The handle owns read-only native storage and
releases its fields through CMeta. Moving the handle preserves the row's
address. Destroying or replacing its owner invalidates all borrows. Do not
shallow-copy a record containing owned buffers or manually clear its fields.
The row can outlive the connection. Keep its descriptor provider loaded.
Use a [session](#session-and-identity-map) to track edits.

`db.from<Row>().count()` returns a signed 64-bit SQL `COUNT(*)`, including
zero for no matches. It counts joined rows, including duplicates and
unmatched left rows, and materializes only the scalar result. `where` and
joins are allowed. Any `distinct`, `group_by`, `having`, `order_by`, `limit` or `offset`
causes `ORM_STATUS_INVALID_STATE` before consuming the relation, even
`offset(0)`. Use [`orm::count()` in a projection](#aggregates-group-by-and-having)
for grouped counts. Reading a page and its total takes two queries.
Use suitable transaction isolation if they must agree.

Each terminal accepts an optional caller-owned transaction from the same
connection. The operation closes its cursor before returning and leaves
transaction control to the caller. Admission, cardinality and SQL count
errors throw `orm::status_error`. Errors while resuming a row Publisher
and unexpected WAIT steps throw `orm::flow_error`. Use `open_async` for
scheduler-driven reads. A successful open consumes the builder even when
reading fails. An eligible `count` consumes its relation when execution starts.

The single-row path shares the same stable storage and destruction rules
as association loading. A shallow native copy could leave two owners for a
text or byte buffer. The scalar uses the existing aggregate plan and bounded
C result API, so counting never needs to decode all matching entities.
Rebuild C++ users together because the relation now tracks whether a count
is allowed. The C ABI and database schema are unchanged. To revert, use
`open()` and explicit row cleanup, and project `orm::count()` into a DTO.

### Mapping design and compatibility

The binding has three distinct responsibilities.

| Owner | Contract |
| --- | --- |
| CMeta | Field descriptors, native layout, buffer reads, copy, move and destruction |
| SaltsUtils DataBind | Generated schema metadata, codec, logical constraints, defaults and presence/NULL bindings |
| TurboDB | Physical column names, key roles and order, parameter storage, identity lookup and transaction boundaries |

The generated [native binding](https://github.com/qigao/salts-utils/blob/a82b02f07318160f97f4ba36b4bffc02d6c0cd28/databind/runtime/data_bind_native_binding.h)
describes presence and NULL bits outside the CMeta field graph.
`orm_message.hpp` reads that binding from the acquired
[MessagePlan](https://github.com/qigao/salts-utils/blob/a82b02f07318160f97f4ba36b4bffc02d6c0cd28/databind/runtime/data_bind_message_plan.h).
The model adapter maps absent fields to omitted assignments and explicit
NULLs to `orm_null()`. Only present values read native payloads. Change
tracking saves the resulting typed values and owns their bytes. This
avoids retaining aliases into mutable fields or treating padding as data.

The C++ adapter builds one immutable plan per model, bounded by
`CMETA_DATA_REFLECTION_MAX_FIELDS`. It derives a DataBind lookup descriptor
with physical column names and preserves native offsets, stable IDs and
field lifecycles. Whole-model reads keep these lookup names in the descriptor
and use the original driver plan. Explicit projections use SQL aliases to
combine several sources into one result record. The canonical CMeta declaration
governs projected rows, raw queries and cleanup.

Unknown or repeated members and duplicate physical columns, including
ASCII case variants, fail during plan construction. Models and C queries
share `orm_identifier_status(view, qualified)`. This inline helper borrows
the input and returns `ORM_STATUS_OK`, `ORM_STATUS_INVALID_ARGUMENT` or
`ORM_STATUS_LIMIT_EXCEEDED`. For example, a nonzero second argument allows
`main.people` as a table. Physical columns must be single identifiers.
Connection budgets still apply when constructing the C query.

Migrate one type at a time. Rebuild callers sharing that type together.
To roll back, use explicit table, column and predicate calls with the original
row binding, then remove the model specialization. No database migration or
driver ABI change is required. See the [SQLite model tests](tests/flow/sqlite/orm_cpp_model_test.cpp)
for owned buffers, generated keys, composite keys, failures and rollback.

### DataBind schema and generated models

Use one [DataBind schema](tests/flow/sqlite/accounts.schema) for the native
records, SQLite DDL and C++ mappings. The pinned [SaltsUtils
compiler](https://github.com/qigao/salts-utils/blob/a82b02f07318160f97f4ba36b4bffc02d6c0cd28/databind/compiler/CLI_OPTIONS.md)
owns the database annotations, type mapping and DDL generation. TurboDB's
[Mustache template](schema/sqlite_model.mustache) consumes the compiler's
normalized SQLite tables, columns, ordered keys, indexes and foreign keys.
The runtime keeps using CMeta VALUE descriptors and DataBind row decoding.
This header-only generation path needs no runtime schema parsing. Database
setup is always explicit. For logical validation, defaults and nullable
messages see [MessagePlan models](#messageplan-models).

These are the three build inputs to the [SQLite test target](tests/flow/sqlite/module.json).
Use `salts-idlc` from the same SDK as the DataBind library. Run from the
repository root with an existing output directory. The installed template
is under `share/turbodb/orm`.

```sh
salts-idlc orm/tests/flow/sqlite/accounts.schema --lang c --output out/accounts.data.h
salts-idlc orm/tests/flow/sqlite/accounts.schema --lang sqlite --output out/accounts.sqlite.sql
salts-idlc orm/tests/flow/sqlite/accounts.schema --lang sqlite --template orm/schema/sqlite_model.mustache --output out/accounts.orm.hpp
```

Use trusted schemas as build sources. Apply the complete SQL transaction to
an empty database with [dbtools schema apply](../dbtools/readme.md). The
compiler also accepts `--lang postgresql` for PostgreSQL bootstrap SQL.
The mapping template and live comparison here target SQLite.

To bind every table, include the generated mapping once per translation unit
through a [shared header](tests/flow/sqlite/orm_cpp_accounts.hpp). Define the
binding hook in [one source file](tests/flow/sqlite/orm_cpp_accounts.cpp)
before that header is first included.

```cpp
// accounts_models.hpp
#pragma once
#define DATABIND_NATIVE_ENABLE_CMETA
#include "accounts.data.h"
#undef DATABIND_NATIVE_ENABLE_CMETA
#define ORM_SQLITE_DECLARE_TABLE ORM_DECLARE_DATABIND_ROW
#include "accounts.orm.hpp"
```

```cpp
// accounts_models.cpp
#define ORM_SQLITE_BIND_TABLE ORM_BIND_DATABIND_ROW
#include "accounts_models.hpp"

auto account_differences(orm::connection &db) {
  return orm::sqlite_schema_diff<Account>(db);
}

auto entry_rows(orm::connection &db) {
  // db_primary_key(1) is account, db_primary_key(2) is sequence.
  return db.select<Entry>().where_key(1, 37).open();
}
```

The template passes each table's source type to `ORM_SQLITE_DECLARE_TABLE(Type)`
and then `ORM_SQLITE_BIND_TABLE(Type)` when defined. It undefines both hooks
after expansion. This keeps the table list in the schema while allowing
native CMeta and MessagePlan bindings to use the same mapping template.
Regenerate the mapping before adopting the hooks. For a mixed schema or to
revert, omit the hooks and keep per-type declarations before the mapping
include and one binding definition per type in a source file. Rebuild all
translation units using these headers together.

The declaration and binding macros take a generated C type name. The
definition calls its `*_native_cmeta_value_bind` once in stable storage.
`orm::row_data<T>()` borrows that descriptor for the lifetime of the provider.
Binding failure throws `orm::status_error` with `ORM_STATUS_TYPE_ERROR`.
A VIEW-only record cannot be used as an owning row. Decoded text and bytes
belong to the caller after a value step. Destroy the row once using
`cmeta_data_value_destroy(&orm::row_data<Attachment>(), &row)`.

Existing CMeta records can instead use `ORM_DECLARE_ROW` and `ORM_BIND_ROW`
with the generated mapping. Each message must name a visible type with
exactly its persistent fields. Unqualified physical names must work as
ordinary unquoted ORM identifiers. The compiled model checks member names
and SQLite storage categories on first use. An INTEGER column alone cannot
prove the signedness or width of a handwritten C++ field. Plain reflected
rows require non-nullable fields and reject incompatible storage, including
DataBind's decimal TEXT representation of a native uint64. A `db_ignore`
field must also be absent from the mapped row.

`orm::sqlite_schema_diff<Row>(db)` borrows an open SQLite connection for
one synchronous, read-only statement against `main`. It returns an owned
`std::vector<orm::schema_difference>`. Each `issue` names the discrepancy and
`object_name()` returns its table, column, index, inline unique column or
foreign key target as a `std::string_view`. The view borrows the name until the
difference is modified, moved or destroyed. A changed foreign key appears as missing and extra.
An empty result means the checked properties match. Connection errors,
result limits and invalid model declarations throw `orm::status_error`.

The comparison covers table presence, column names, declared types,
nullability, generated columns, primary key order, index uniqueness and
ordered columns, and foreign key pairs and actions. It does not compare
CHECK expressions, defaults, AUTOINCREMENT, seed rows or constraint names.
It neither emits migrations nor runs DDL. Verify constraint behavior against
the selected driver as in the [compiled schema tests](tests/flow/sqlite/orm_cpp_schema_test.cpp).

Adopt generated mappings per schema. Remove any handwritten `orm::model<T>`
specializations for its messages and review positional key calls before
switching. To roll back, restore the previous mappings and their key order.
Existing databases require a separate migration decision. Regenerate and
run the schema tests on SDK upgrades because the template depends on the
compiler's database context, including its leading NOT NULL and identity tokens.

#### Diagnosing model errors

| Diagnostic | What to check |
| --- | --- |
| Missing ORM table mapping | Include the generated mapping or specialize `orm::model<Row>` before a typed query. For a result-only DTO, use `open<Row>()` or `project(...)`. |
| Missing ORM row binding | Put the matching `ORM_DECLARE_*` macro in the shared header. An unresolved `row_data` at link time means the definition also needs to be linked. |
| Missing SQLite metadata | Schema comparison requires the generated table. Association loading needs the child table's generated foreign keys. |
| Session associations expect pointers | Pass pointers owned by this session. Use the standalone relationship functions for contiguous row values. |

### Batch associations

The generated SQLite model header includes `<orm_association.hpp>`. Use
`has_many<Child>` or `belongs_to<Parent>` to load full models in batches.
The child schema supplies the foreign key, including renamed columns and
the declared order of a composite key. This keeps relationship definitions
in DataBind and avoids a query for each input row. For a flat result,
ordering across tables or a few projected fields, use a
[JOIN](#projection-and-joins) to stream a single query instead.

```cpp
auto account_entries(orm::connection &db, orm::transaction &tx) {
  auto accounts = db.select<Account>().order_by(&Account::id);
  return orm::has_many<Entry>(db, tx, std::move(accounts));
}

auto entry_owners(orm::connection &db, const std::vector<Entry> &entries) {
  return orm::belongs_to<Account>(db, entries, {"owner", 100});
}

auto transfer_senders(orm::connection &db, const std::vector<Transfer> &transfers) {
  auto sender = orm::via(&Transfer::sender);
  sender.batch_size = 100;
  return orm::belongs_to<Account>(db, transfers, sender);
}

auto entry_receipts(orm::connection &db, const std::vector<Entry> &entries) {
  return orm::has_many<Receipt>(db, entries, orm::via(&Receipt::owner, &Receipt::number));
}
```

Both functions borrow `db` and optionally `tx` for the synchronous call.
Pass an rvalue `db.select<Source>()` from that connection, or a contiguous
range such as a C array, `std::array` or `std::vector`. The loader closes
the source cursor before it opens any related cursor. When supplied, `tx`
covers every statement and stays under caller control. Without a transaction
the reads can observe different database states.

Before consuming a selection or reading any keys, the loader checks
[connection state](#connection-state) and, when supplied,
[transaction state](#transaction-state). This also covers empty ranges
and all-NULL keys without issuing SQL. A closed or failed connection, a
moved-from or completed transaction, or a transaction from a different
connection raises `orm::status_error` with `ORM_STATUS_INVALID_STATE`.
An in-progress transaction control operation raises `ORM_STATUS_BUSY`.
If this check fails, the caller can still use the original selection.

`orm::via(child_member, ...)` returns a reusable selector for both directions
and for the corresponding session calls. Supply every **child** member in
the foreign key's declared order. The compiler checks the child type.
CMeta resolves the members to physical columns, including `owner_id` and
`entry_no` in the example. At load time the parent table and the ordered
columns must identify exactly one generated foreign key. The selector
borrows only immutable model names. A null member pointer fails at creation.
Missing, reversed or ambiguous keys and a zero `batch_size` raise
`orm::status_error` with `ORM_STATUS_INVALID_ARGUMENT` before consuming the selection.
Use a constraint name to distinguish keys with identical child columns
and parent table.

`orm::association_options{foreign_key, batch_size}` borrows an exact
`db_foreign_key` constraint name during the call. Omit the name only when
one foreign key connects the tables. For example, in the
[accounts schema](tests/flow/sqlite/accounts.schema), a `Transfer` can name
either `"payer"` or `"payee"` to load an `Account`. Unknown and ambiguous
keys and zero batch sizes raise `orm::status_error` with
`ORM_STATUS_INVALID_ARGUMENT` before opening any cursor. SQLite's
`pragma_foreign_key_list` omits constraint names, so the loader reads
them from generated metadata and `sqlite_schema_diff` checks the column
pairs and actions.

The move-only result has one position per input, in input order.

- `size()` counts positions. For a selection, `source(i)` borrows the
  retained source row. A caller-supplied range is borrowed only during
  the call and the result has no `source(i)` accessor.
- `has_many` returns a group at `result[i]` of type
  `const std::vector<const Child *> &`, empty for no matches. Child order
  within a group is unspecified. `belongs_to` returns `const Parent *`.
  A fully supplied key with any SQL NULL component has no match and yields
  an empty group or `nullptr`. An absent MessagePlan key field is invalid.
  A non-null key with zero or multiple parents raises `ORM_STATUS_CONSTRAINT`.
- Repeated keys share a group and its rows. `row_count()` counts stored
  related rows. `query_count()` counts all statements, including the source
  selection when supplied. Empty or all-NULL input needs no related query.
- References and pointers borrow the result's storage. Keep the owning
  result alive and never clear its native rows or buffers manually.
  Access past `size()` throws `std::out_of_range`.

Keys support integers in SQLite's signed 64-bit range, TEXT with binary
equality and BLOB, including embedded zeros. The loader deduplicates whole
tuples and binds a disjunction of equality groups. Each group matches all
components of one tuple. With `k` columns per key the maximum distinct keys
per query is `min(batch_size, floor(min(max_parameters, max_predicates) / k))`.
The default batch size is `ORM_C_DEFAULT_MAX_PREDICATES`. Configure
`max_parameters`, `max_predicates` and `max_parameter_bytes` on `orm::config`
before connecting. Text and BLOB bytes can force an earlier batch boundary.

`max_result_rows` caps input positions and total related rows separately.
Across all batches `max_result_bytes` charges `sizeof(Row)` plus text and
BLOB lengths for all retained source and related rows. Index and container
overhead is additional. Each query still enforces its own limits. A key
that cannot fit or an excessive retained result raises `orm::status_error`
with `ORM_STATUS_LIMIT_EXCEEDED`. A failed cursor step raises `orm::flow_error`.
Failures discard the partial result and release the cursor.

Using the core for this check captures commits and rollbacks made through
the C API as well as C++. A flag in the C++ object would miss native
calls, and a probe query would change the statement count.

Deploy a core exporting `orm_connection_check` and `orm_transaction_check`
before using the updated association headers. Existing C symbols, structure
layouts and driver interfaces are unchanged. Regenerate the SQLite model
header with the matching template to use named keys. Rebuild all C++
translation units together because `connection` and `selection` carry limit
and connection identity information. To roll back, restore the previous
headers, template and binaries together. Older loaders can accept a stale
transaction when no statement opens. No database migration is required.

### MessagePlan models

Choose this path when a model must enforce DataBind constraints on reads and
whole-record writes or distinguish a missing field from SQL NULL. Generate the
owning C codec, SQL and mapping from [one schema](tests/flow/sqlite/settings.schema).
Compile the generated `settings.c` as C. The [Slate test target](tests/flow/sqlite/module.json)
links `orm_cpp`, `data_bind`, `cserde` and `cmeta_cstl` directly.

Starting with 0.1.17, the Slate package for `turbo_orm` exposes `data_bind`
as a public dependency. The installed `orm_message.hpp` calls DataBind directly,
and Linux linkers must resolve the shared library when linking applications.
Import the matching SaltsUtils package from the release manifest. Older package
metadata only records DataBind as a runtime dependency, so applications using
those packages must declare their direct DataBind link requirements explicitly.

```sh
salts-idlc orm/tests/flow/sqlite/settings.schema --lang c --output out/settings.h --source-output out/settings.c
salts-idlc orm/tests/flow/sqlite/settings.schema --lang sqlite --output out/settings.sqlite.sql
salts-idlc orm/tests/flow/sqlite/settings.schema --lang sqlite --template orm/schema/sqlite_model.mustache --output out/settings.orm.hpp
```

```cpp
// settings_models.hpp
#pragma once
#include <orm_message.hpp>
#include "settings.h"
#define ORM_SQLITE_DECLARE_TABLE ORM_DECLARE_MESSAGE
#include "settings.orm.hpp"
// Projection-only messages have no db_table entry.
ORM_DECLARE_MESSAGE(RatingSummary);
ORM_DECLARE_MESSAGE(ScoreStats);
ORM_DECLARE_MESSAGE(ScoreRange);
```

```cpp
// settings_models.cpp
#define ORM_SQLITE_BIND_TABLE(Type) ORM_BIND_MESSAGE(Type, Settings)
#include "settings_models.hpp"
ORM_BIND_MESSAGE(RatingSummary, Settings);
ORM_BIND_MESSAGE(ScoreStats, Settings);
ORM_BIND_MESSAGE(ScoreRange, Settings);

auto save_preference(orm::connection &db, int user_id) {
  Preference row{};
  row.id = user_id;
  row.weight = 3;
  row.score = 0;
  orm::set_field_state(row, &Preference::score, orm::field_state::value);
  orm::set_field_state(row, &Preference::note, orm::field_state::null);
  // revision is absent, so SQLite supplies the declared default on INSERT.
  return db.insert(row).execute();
}
```

`ORM_DECLARE_MESSAGE(Name)` exposes the generated `Name_t` as `Name` and
declares the binding. `ORM_BIND_MESSAGE(Name, Schema)` uses the generated
`Schema_codec_create` and `Name_native_artifact` providers. First use creates
one codec per schema in the provider module and acquires its immutable
MessagePlan per record. Call `orm::row_data<Preference>()` during startup to
prepare explicitly. The codec owns the plan and borrows static generated
metadata. Keep that module loaded until every Publisher, subscription and
row has been released. The plan and physical mapping are reused across calls.

`orm::field_state_of(row, member)` returns the logical state of a generated
message member, including DTOs without a table mapping.
`orm::set_field_state(row, member, state)` changes only the state
bits. Initialize the row before use. Assigning a C++ member alone leaves its
optional presence unchanged. Invalid transitions on a required or
non-nullable field throw `orm::status_error(ORM_STATUS_INVALID_ARGUMENT, ...)`
before changing the row. Any owned text stays owned even when hidden by
NULL or absence. Release caller-owned records once with the generated
`Preference_clear(&row)`. A `row_result` releases its own record.

| State | INSERT | UPDATE | Read |
| --- | --- | --- | --- |
| `absent` | Omit assignment, use database default | Leave stored value intact | Missing optional input uses the logical default if declared |
| `null` | Bind SQL NULL | Bind SQL NULL | A NULL token requires a nullable field |
| `value` | Bind the value, including zero | Replace the column | Decode and validate |

The SQLite generator in SaltsUtils 0.1.18 makes optional columns nullable.
Use `optional nullable` for SQL NULL or `optional ... default ...` for
non-nullable values with defaults. The latter rejects a stored SQL NULL.
A nullable logical field mapped to NOT NULL fails admission. Default
expressions in an existing database still need independent verification.

`insert(row)` and `update(row)` validate the complete message before making
the command. This includes any generated or read-only fields carrying logical
constraints. Validation failures throw `orm::status_error` with
`ORM_STATUS_VALIDATION_ERROR`. A conflicting absent and NULL state gives
`ORM_STATUS_TYPE_ERROR`. Successful construction copies the assignments.
Demand on the returned Publisher executes the command. Message models omit
`patch<Row>` because the public native plan validates a complete record.
Use `update(row)` with absent optional members for selective changes. Explicit
SQL and untyped query builders stay outside this logical validation contract.

`select<Preference>()` translates the physical `user_id` label to `id`
before DataBind validates the row. For `raw(...).open<Preference>()`, return
canonical names, for example `select user_id as id, weight from preferences`.
Missing required input or a failed constraint produces `CFLOW_STEP_ERROR`
and rolls back partially initialized fields. Sync, transaction and async
reads use the same plan. CFlow copy and move preserve both presence and
NULL bits alongside CMeta-managed members.

The C entry point `orm_query_open_message_flow` takes the query, optional
transaction, canonical flow config, native MessagePlan, optional projection,
optional async config, empty output Publisher and error. Pass at most one of
transaction and async config. Projection fields give SQL labels in canonical
field order with identical offsets and types. Keep both descriptors and the
plan alive until Publisher destruction. An incompatible projection returns
`ORM_STATUS_TYPE_ERROR` without consuming the query. For canonical names use
`orm_query_open_message_flow(q, NULL, &flow, plan, NULL, NULL, &out, &error)`.
On success destroy `out` with `cflow_publisher_destroy`.

Adopt this mode per generated schema. Rebuild all translation units using
its row types together. The owning C codec uses a different native layout
from the plain generated C header. To roll back, restore the original
bindings and build inputs together after checking that stored NULLs and
defaults are representable. No driver ABI or database migration is implicit.
See the [SQLite MessagePlan tests](tests/flow/sqlite/orm_cpp_message_test.cpp).

### Membership and intervals

Call the methods on `orm::field(&Row::member)`. Each returns a reusable
predicate for `select<Row>()` or `from<Row>()`. After a JOIN all referenced
models must be in scope. The [checkout example](examples/checkout.cpp)
uses a braced list. A vector can supply the values at runtime.

```cpp
auto selected_entries(orm::connection &db, const std::vector<int> &accounts) {
  const auto owner = orm::field(&Entry::account);
  const auto sequence = orm::field(&Entry::sequence);
  const auto score = orm::field(&Account::score);
  return db.from<Entry>().inner_join(&Entry::account, &Account::id)
      .where(owner.in(accounts) && sequence.not_in({7, 11}))
      .where(score.between(60, 90) || sequence.not_between(10, 20))
      .count();
}
```

| Expression | Predicate for non-NULL values |
| --- | --- |
| `x.in({a, b})` | `(x = a OR x = b)` |
| `x.not_in({a, b})` | `x != a AND x != b` |
| `x.between(lo, hi)` | `x >= lo AND x <= hi` |
| `x.not_between(lo, hi)` | `(x < lo OR x > hi)` |

- Supply a homogeneous braced list or a sized range such as a C array,
  `std::array` or `std::vector`. An empty list throws `orm::status_error`
  with `ORM_STATUS_INVALID_ARGUMENT`. Decide what an empty selection means
  before building the filter. A bare string is a single value, so write
  `name.in({"Alice"})` for a singleton.
- Elements follow the [member equality rules](#member-predicates-and-partial-updates).
  Use `std::string_view` or `vstr` for counted text. The predicate copies
  each element, including text and BLOB bytes, before returning. A null
  string pointer throws `ORM_STATUS_NULL_VALUE`. SQL NULL cannot be a list
  element or endpoint. All four predicates exclude NULL rows, even when
  negated. Add `|| field.is_null()` to include them.
- Intervals use the field's ordering comparisons. Boolean and binary
  fields support membership only. A generated `bool8` accepts 0 and 1 for
  membership and rejects intervals with `ORM_STATUS_TYPE_ERROR`. Endpoints
  stay in caller order. For `lo > hi` the interval is empty and its
  complement includes every non-NULL value.
- The C++ builder expands a list of `n` values into `n` conditions and
  parameters, including duplicates. Each interval uses two. Saved lists
  take linear space plus the copied payload. Connection limits apply when
  adding the whole group and rendering SQL. A rejected `where` leaves
  previous filters intact. There is no automatic splitting into queries.

This expansion reuses the grouped SELECT plan and preserves parameter
binding and SQL NULL semantics across drivers. Large lists can hit statement
limits sooner than a native IN clause. The C API and driver ABI are unchanged.
Rebuild C++ users of the new methods. For earlier headers, use the comparisons
above for fixed inputs or [parameterized SQL](#explicit-queries) with one
placeholder per list element.

### Member predicates and partial updates

Use the same `person_row` mapping to filter and order by C++ members. Each
`where` adds an AND condition. A saved expression can be used in multiple
queries, including transactional and asynchronous selections.

```cpp
auto matching_people(orm::connection &db) {
  const auto id = orm::field(&person_row::id);
  const auto score = orm::field(&person_row::score);
  const auto eligible = (score >= 90) || ((score >= 60) && (id == 7));
  return db.select<person_row>().where(eligible).where(id > 0)
      .order_by(&person_row::score, orm::order::desc).then_by(&person_row::id)
      .limit(10).open();
}

std::uint64_t change_score(orm::connection &db, int id, long previous, long next) {
  return db.patch<person_row>(id)
      .expect(&person_row::score, previous)
      .set(&person_row::score, next)
      .affected();
}
```

`orm::field(&Row::member)` resolves a member against the CMeta layout using
a default-constructed standard-layout row. It returns a typed field reference
that holds a field index. The model and field names remain in the static
mapping. Null member pointers are rejected. Row types should support empty
construction without acquiring resources.

- Use `==`, `!=`, `<`, `<=`, `>`, `>=`, `is_null()` and `is_not_null()`.
  [Boolean](#boolean-columns) and binary members allow equality and null tests.
  Text members also accept `like(pattern)` and `not_like(pattern)`.
  Null predicates do not make a nonnullable row able to decode SQL NULL.
- Comparison and patch operands must match the member category. Integral
  fields exclude booleans and reject values outside the reflected range.
  Floating fields accept arithmetic values other than booleans. For `tstr` and
  generated text fields pass literals or `std::string_view` directly, including for `like`,
  `not_like`, `set` and `expect`. Pass an `orm_blob_t` for generated bytes. Fixed
  unsigned byte arrays require an exact-size `orm_blob_t`.
- Both operands of `&&` and `||` are constructed. Keep the usual C++ precedence
  or add parentheses. Expressions own text and binary inputs. On successful
  `where(expression)` the query owns its copy. Invalid terms and limit
  failures leave earlier predicates intact. Admission errors carry the
  C status in `orm::status_error`.
- `patch<Row>(keys...)` requires the full key in the same order as `where_key`. Each
  successful `set`, [`increment` or `decrement`](#guarded-arithmetic-updates)
  copies one assignment. Key, generated,
  insert-only, read-only and repeated fields fail before mutation. An empty
  patch raises `ORM_STATUS_INVALID_STATE`. Only assigned columns are written.
  Choose `affected()` for a synchronous count or `execute()` for a Publisher.
- `expect(member, original)` adds an equality condition to the full key in
  the same UPDATE. Each guard copies the operand, uses the mapped column and
  consumes the normal predicate and parameter budgets. Multiple guards combine
  with AND. A member can occur once in `expect`, once as an assignment target
  and repeatedly in `where`. Repeating an `expect` for the same member raises
  `ORM_STATUS_INVALID_ARGUMENT`. A failed guard registration
  leaves earlier clauses intact. Check the error before executing the patch.
  Guards alone cannot satisfy the assignment requirement.
- Guards can compare read-only columns such as a database-maintained revision.
  The caller or database must advance the revision. No version is inferred.
  A changed value can later revert, so an original-value check cannot detect
  every intervening write. Patches accept non-null operands and remain
  unavailable for MessagePlan models. Use tracked edits for nullable originals.
  Omitting both `expect` and `where` leaves only the key filter.

Rebuild C++ callers together because `patch_command` now records guarded
fields. Equality guards use ordinary C predicates. To revert, keep the same
key and original-value conditions in a parameterized UPDATE, consume the
command Publisher and check its count. Dropping the guard would allow a
stale write to overwrite another caller's edit.

### Pagination

Use a unique order for the selected rows. Each `order_by` replaces the
previous order. For a composite key such as `(account, sequence)`, fix
`account` in the filter and page by `sequence`. The caller passes the last
sequence returned on the previous page. Omit that condition on the first page.

```cpp
auto entry_page(orm::connection &db, int account, std::optional<int> after) {
  auto page = db.select<Entry>().where(&Entry::account, account);
  if (after) page.where(orm::field(&Entry::sequence) > *after);
  return std::move(page).order_by(&Entry::sequence).limit(25).open();
}
```

Use `<` for a descending page. This keyset filter keeps an insertion before
the cursor from repeating a row. `offset(n)` skips positions in the current
result, which can shift between reads. An explicit transaction with suitable
isolation is needed for a consistent snapshot. A join can repeat the root
key, so check uniqueness on the joined result. Append a unique tie breaker
with `then_by` when the leading key has duplicates. See the
[two paging strategies](tests/flow/sqlite/orm_cpp_schema_test.cpp).

For a SQLite view `people` that can repeat the same person and score,
deduplicate the pair before taking a page. The `person_row` mapping resolves
the physical column names. Two scores for the same person still produce two rows.

```cpp
auto page = db.select<person_row>().distinct()
    .order_by(&person_row::score, orm::order::desc)
    .then_by(&person_row::id, orm::order::desc)
    .limit(25).offset(50).open();
```

`limit(0)` returns no rows. A limit above `max_result_rows` fails at query
construction. The [SQLite](https://www.sqlite.org/lang_select.html#the_limit_clause)
and [PostgreSQL](https://github.com/postgres/postgres/blob/master/src/backend/parser/parse_clause.c)
renderers reject a limit or offset above `INT64_MAX` with
`ORM_STATUS_OUT_OF_RANGE`. MySQL retains its unsigned range. The generic
plan stores both values independently and never adds them together.

### Transaction isolation and failure

`db.begin(isolation)` returns a move-only transaction and defaults to
`ORM_ISOLATION_SERIALIZABLE`. Pass it to a [synchronous read](#synchronous-reads),
`open(tx)`, `affected(tx)` or `execute(tx)` on the same connection. Destroy all dependent
Publishers before calling `commit()`
or `rollback()`, including Publishers that have already returned a terminal
step. Both calls report control errors through `orm::status_error`. Use the
transaction handle for transaction control throughout its lifetime.

| Driver | Mapping of the requested isolation level |
| --- | --- |
| [SQLite](backends/sqlite/backend.c) | All five levels issue `BEGIN`. The driver keeps the connection's SQLite settings. |
| [PostgreSQL](backends/postgresql/backend.c) | Read uncommitted and read committed request `READ COMMITTED`. Repeatable read and snapshot request `REPEATABLE READ`. Serializable requests `SERIALIZABLE`. |
| [MySQL](backends/mysql/backend.c) | Requests the corresponding native level for the four standard levels. Snapshot returns `ORM_STATUS_INVALID_ARGUMENT`. |

SQLite's [conflict policy](https://www.sqlite.org/lang_conflict.html)
determines whether an error ends one statement or the whole transaction.
The driver observes a full [rollback](https://www.sqlite.org/c3ref/commit_hook.html)
for both commands and row cursors. After a full rollback, further writes
and commit through that handle fail. Explicit rollback or final release
acknowledges the completed rollback without touching a later transaction.
An ordinary `ABORT` constraint failure leaves the transaction active.
The [SQLite tests](tests/flow/sqlite/orm_cpp_model_test.cpp) exercise both
outcomes, including `RETURNING` and trigger errors.

In a [failed PostgreSQL transaction](https://www.postgresql.org/docs/current/tutorial-transactions.html),
the server can complete `COMMIT` by rolling back. The driver checks
[libpq transaction status](https://www.postgresql.org/docs/current/libpq-status.html)
before sending `COMMIT` and returns `ORM_STATUS_INVALID_STATE` for a failed
block. Roll back the transaction or use `orm_transaction_rollback_to_savepoint`
with a savepoint created before the error. If a deferred constraint has
already ended the block, the unfinished handle rejects further statements
and commit. Release it before starting new work. See the
[live PostgreSQL suite](tests/e2e/postgresql/orm_owner_postgres_test.c).

These checks live in the drivers because the same command error can have
different effects on native transaction state. They preserve the C ABI,
the mandatory rollback policy for active transactions and the handling of
unknown commit outcomes. Deploy updated driver modules alongside the core.
Restoring an earlier driver restores its previous error handling. No schema
migration is involved.

### Unit of work and change tracking

Include `<orm_unit_of_work.hpp>` to stage synchronous, ordered writes for
several mapped types. The caller chooses the records and when to commit.
Editing holds no open transaction. For a single known assignment
`patch<Row>` avoids snapshot storage. Use `affected(tx)` or `execute(tx)`
when the caller already owns the transaction or needs a different isolation
level.

```cpp
#include <orm_unit_of_work.hpp>

// current is an existing row. new_score, newcomer and obsolete_id are
// application inputs. Use separate keys for these three operations.
std::size_t save(orm::connection &db, person_row &current, long new_score,
                 const person_row &newcomer, int obsolete_id) {
  orm::unit_of_work work(db);
  work.track(current);
  current.score = new_score;
  work.insert(newcomer);
  work.remove<person_row>(obsolete_id);
  return work.commit();
}
```

- `track(row)` requires a mutable lvalue with a unique, complete model key.
  It borrows the current row and saves an independent copy of the original
  field values, including TEXT and BLOB bytes. Keep that row at a stable
  address until commit, discard or destruction. In particular, growing a
  vector can invalidate tracked references. Register each table and key
  tuple once. Register before editing.
- `insert(row)` and `remove<Row>(keys...)` build the existing model commands
  immediately and copy their inputs. Later edits cannot change them.
  Deletion is by full key alone, in the same order as `db.remove<Row>`.
  Commands are independent and run in registration order. Inserts leave
  database-generated values in the database.
- `insert_many(rows)` stages a sized range of mapped rows in iteration order.
  C arrays, `std::array` and `std::vector` work. Both `unit_of_work` and
  `session` borrow the range only during the call. Each row follows the same
  validation, mapping and parameter copying rules as `insert(row)`. An empty
  range adds nothing to an active scope. A closed scope rejects even an empty
  range. The method returns `void` and issues no SQL.
- If any row fails admission, the entire range is removed, its budget is
  restored and earlier edits remain staged. A failure during `commit()`
  affects the whole transaction, including earlier commands. One INSERT
  per row preserves each message's optional columns and database defaults.
  The [checkout example](examples/checkout.cpp) stages its two order lines
  with `cart.insert_many(lines)` and commits them with both inventory updates.
- `commit()` consumes the work before checking the connection or scanning
  tracked rows. If the connection moved, a failed commit releases staged
  commands and ends all row borrows. Moving the connection back cannot
  revive the work. A valid commit checks every tracked row before opening
  a transaction. It ignores unchanged fields and compares buffers by length
  and contents. It rejects non-finite numbers and edits to keys, generated,
  insert-only or read-only fields. A clean unit returns zero without starting
  a transaction. Otherwise it opens one `db.begin()` transaction and returns
  the number of executed commands after successful commit.
- `discard()` and destruction end the unit and drop pending work without
  executing it. The caller owns its rows, including their buffers.
  Database rollback leaves local edits in place. Reload before starting new
  work on stale records. Keep the connection open, alive and unmoved.
  Use one thread and leave all tracked rows untouched during commit.

For MessagePlan rows, registration and commit validate the whole message.
An unchanged absent field is omitted. A transition between absent and
present has no comparable pair of stored values and raises
`ORM_STATUS_INVALID_ARGUMENT`. Use a full read before editing such a field.
Explicit NULL and value transitions are supported. See the
[MessagePlan cases](tests/flow/sqlite/orm_cpp_message_test.cpp).

For a score change the generated update has the form
`UPDATE people SET points = ? WHERE person_id = ? AND points = ?`.
The last argument is the original score. An original NULL uses `IS NULL`.
This guards each changed column and preserves independent updates to other
columns. The database applies its own equality and collation rules.
A change followed by restoration of the original value is undetectable.
Enforce cross-column invariants in the database when concurrent writers
can change other columns.

Automatic guards cover tracked updates only. A staged `remove<Row>(key)` deletes
by key even if a peer changed a non-key column. Direct `update` and `patch`
also use their declared keys. If the decision depends on a value read
earlier, use [`patch.expect`](#member-predicates-and-partial-updates) and check the
affected row count, or keep the read and write in a suitable explicit
[transaction](#transaction-isolation-and-failure).

Every command in a unit of work must affect exactly one row. Zero or
multiple affected rows raise `orm::status_error` with `ORM_STATUS_CONSTRAINT`.
Command step failures
raise `orm::flow_error`. Transaction errors preserve their status. The
transaction owner rolls back an active transaction on scope exit. An
`ORM_STATUS_COMMIT_UNKNOWN` result must be reconciled with the database
before any new attempt. The unit never retries. A registration failure
leaves previously accepted entries staged.

The connection's `max_result_rows` caps staged operations. Its
`max_result_bytes` budget charges `sizeof(Row)` for each tracked row or
insert and `sizeof(orm_value_t)` per delete key component, plus the
retained TEXT and BLOB lengths. Index, field metadata and query plan
overhead are additional. Each statement enforces the normal query limits,
including parameters for the original values. Exceeding a budget raises
`ORM_STATUS_LIMIT_EXCEEDED`.

This opt-in C++ header uses the existing CMeta mapping, DataBind validation,
command Publisher and transaction APIs. It requires no schema or driver
changes. To roll back, restore explicit commands in a caller-owned
transaction and retain the original-value predicates if needed. See the
[SQLite transaction tests](tests/flow/sqlite/orm_cpp_model_test.cpp) and
[generated BLOB key tests](tests/flow/sqlite/orm_cpp_schema_test.cpp).

### Session and identity map

Use `<orm_session.hpp>` to let a short-lived `orm::session` own decoded
entities and track their original values. Each loaded row has one stable
address within that session. This is useful when business logic reaches
the same row through a lookup, a selection and a relationship. The
[unit of work](#unit-of-work-and-change-tracking) remains available for
caller-owned records and the streaming API keeps large scans incremental.

```cpp
#include <orm_session.hpp>

// Uses the generated Account and Entry mappings above.
std::size_t set_score_if_entries_exist(orm::connection &db, int account_id, int score) {
  orm::session edits(db);
  auto *account = edits.find<Account>(account_id);
  if (!account) throw std::runtime_error("account missing");

  auto entries = edits.load(db.select<Entry>()
      .where(&Entry::account, account_id));
  auto owners = edits.belongs_to<Account>(entries);
  // The parent is already loaded. Every owners[i] points to account.
  if (owners.size()) owners[0]->score = score;
  return edits.commit();
}
```

`session(db)` borrows an open connection. Keep it alive and unmoved. Use
one thread and one session per editing scope. Reads are synchronous and
close their cursors before returning. A session does not hold a transaction
between reads, so it provides no database snapshot across statements.

Session and unit of work operations use the [connection state check](#connection-state)
even for a cache hit, an empty insert range or a clean commit. Checking the
pointer alone misses a successful close through either the C or C++ handle.
Reading the existing owner state also covers terminal failures without a
second flag in the wrapper. A closed or failed connection raises
`orm::status_error` with `ORM_STATUS_INVALID_STATE`. You can still inspect
owned rows, call `size()` or discard the work.

- `find<Row>(keys...)` accepts the same key order and checked types as
  `where_key`. A hit returns the managed `Row *` without SQL. A miss reads
  the complete row and returns `nullptr` if absent. Missing rows are never
  cached. The identity uses the physical table and complete typed key.
  Text and BLOB keys use exact bytes. Use one model per table. A cached
  identity with an incompatible native binding raises `ORM_STATUS_TYPE_ERROR`.
- `load(db.select<Row>()...)` consumes a selection from the same connection
  and returns `std::vector<Row *>` in query order. It always runs the
  selection. An existing entity keeps its local state and original snapshot.
  For example, a peer can change a score from 10 to 12 while the session
  holds a local edit of 11. A selection for 12 finds the key and returns
  the existing object with 11. Commit still compares the database against
  10 and rolls back the batch on conflict. A fresh session reads 12.
  A result containing a duplicate primary key raises `ORM_STATUS_CONSTRAINT`.
  `size()` counts distinct managed entities.
- `has_many<Child>(parents, options)` and `belongs_to<Parent>(children, options)`
  take contiguous ranges of pointers owned by this session, including
  `load` results, `std::array{account}` and a child group from `has_many`.
  Both sides need primary keys and the child needs generated SQLite
  foreign-key metadata. `options` follows the
  [batch association rules](#batch-associations). Null or foreign pointers
  fail with `ORM_STATUS_INVALID_ARGUMENT`.
- The returned `association_view` owns its grouping. `view[i]` borrows a
  group of mutable child pointers or returns a mutable parent pointer,
  possibly `nullptr` for a NULL foreign key. `row_count()` includes cached
  rows. `query_count()` counts the related statements. A complete parent
  primary key can be resolved from memory. Only missing parents are batched
  and charged against the SQL parameter limits. For example, a two-column
  key already in memory needs no parameters. An uncached key of the same
  shape requires room for at least two in one statement.
  Alternate unique keys and child collections require SQL. Group membership
  reflects the supplied source keys and stored matches at load time.
  Editing a foreign key never rewrites a previously returned group.
- `insert(row)`, `insert_many(rows)` and `remove<Row>(keys...)` stage independent commands under
  the unit of work rules. They leave the identity map and read results
  unchanged until the scope ends. `commit()` consumes the session's work,
  validates tracked rows and returns the number of committed commands.
  `discard()` or destruction drops pending writes. A commit failure ends
  the editing scope. Start a fresh session to read current database state.

The [AccountLink fixture](tests/flow/sqlite/accounts.schema) references
`Account` by the unique pair `(tenant, code)`. The session identifies an
account by its primary key `id`. A lookup by the pair therefore queries
the database even when the matching `Account` is already in memory.

```cpp
auto links = edits.load(db.select<AccountLink>()
    .order_by(&AccountLink::id));
auto by_code = orm::via(&AccountLink::tenant, &AccountLink::code);
by_code.batch_size = 2;
auto accounts = edits.belongs_to<Account>(links, by_code);
```

With four links referring to three distinct pairs and room for two pairs
per statement, `accounts.size()` is four, `row_count()` is three and
`query_count()` is two. The source selection was a separate `load` call.
Repeated pairs return the same pointer. SQL determines which account
matches, and the session preserves its local edits. If two stored rows
claim the same primary key across batches, the session rejects the result
with `ORM_STATUS_CONSTRAINT` and removes only the newly admitted rows.

All returned entity pointers borrow the session and stay valid through
commit or discard until session destruction. Do not clear, free or shallow
copy a managed native row. Preserve the native ownership contract when
editing buffers. The session releases them through the bound CMeta
lifecycle. Key changes are invalid. An unchanged cached row is never
revalidated against the database on commit. Modified columns use the
original-value predicates described above.

`max_result_rows` limits managed rows and pending explicit commands
together. The retained `max_result_bytes` budget charges the native row
and its independent original snapshot at admission, each at `sizeof(Row)`
plus TEXT and BLOB lengths. Index overhead and subsequent caller edits are
additional. Each read also observes its own result limits. A failed read
removes only entries added during that call and restores their budget.
Earlier edits and staged commands survive. No automatic eviction occurs.

Adopt this C++ API one editing scope at a time. Rebuild C++ callers
together and deploy the matching core as described under
[batch associations](#batch-associations). To roll back,
restore the previous headers and binaries together. With older headers,
discard the work after any failed commit and end editing before closing
the connection. The [model](tests/flow/sqlite/orm_cpp_model_test.cpp),
[generated schema](tests/flow/sqlite/orm_cpp_schema_test.cpp) and
[MessagePlan](tests/flow/sqlite/orm_cpp_message_test.cpp) suites exercise
identity reuse, validation and rollback.

### Projection and joins

Use the generated `Entry` and `Account` mappings above to select a subset of
columns. Bind the result once in a source file. It needs no table or key.

```cpp
struct EntryScore { int accountId; int sequence; int score; };
cmeta_reflect_value(EntryScore, "app.EntryScore",
    cmeta_field(int, accountId)
    cmeta_field(int, sequence)
    cmeta_field(int, score)
);
ORM_BIND_ROW(EntryScore);

orm::publisher<EntryScore> selected_entries(orm::connection &db, int account) {
  const auto recent = orm::field(&Entry::sequence) > 100;
  const auto high_score = orm::field(&Account::score) >= 90;
  return db.from<Entry>()
      .inner_join(&Entry::account, &Account::id)
      .where(recent || high_score)
      .where(&Entry::account, account)
      .order_by(&Entry::sequence, orm::order::desc).limit(5)
      .project(orm::as(&Account::id, &EntryScore::accountId),
               orm::as(&Entry::sequence, &EntryScore::sequence),
               orm::as(&Account::score, &EntryScore::score))
      .open();
}
```

`from<Row>()` starts a move-only query. Each `inner_join(left, right)` or
`left_join(left, right)` adds one equality between a member of an existing
source and a member of a new model. Repeated tables, table aliases, compound
ON conditions and self joins are unsupported. Use explicit SQL for those
cases. Combine member predicates from any joined sources with `&&` and `||`.
All referenced models must be in the relation at the point of `where`.
A single-model `select<Row>()` accepts predicates for that model only.
Separate `where` calls combine with AND. The example applies the account
filter to both branches. A filter on the right table runs in WHERE, so it
can exclude unmatched rows of a left join.

Each term retains its physical table and column until the relation copies
the qualified names into one C condition group. This preserves parentheses
and bound values without building SQL in business code. The C plan, driver
protocol and generated metadata are unchanged. Rebuild C++ users together
because saved predicates now carry table views. To roll back, keep named
association options and use single-source expressions or parameterized SQL
for mixed OR conditions before restoring the earlier headers.

`orm::as(source, destination)` pairs member pointers. Source members use
qualified physical names such as `accounts.account_id`. Destination members
supply quoted canonical labels such as `"accountId"`. Both joins and
projections require matching C++ member types, with `tstr` and
`databind_native_text` also accepted as a text pair. The compiler checks the
source types and common destination type. Supply every reflected destination
member exactly once in any order, including optional fields. Missing or
duplicate destinations throw `orm::status_error` with
`ORM_STATUS_INVALID_ARGUMENT` before the query is consumed.

`project(...)` ends the builder. Use [`first`, `one` or `exists`](#synchronous-reads)
or call `open()`, `open(tx)` or `open_async(config)`. Use `std::move` for a
named builder when joining, projecting or opening. A Publisher owns the query
and uses the existing CMeta and DataBind lifecycle. An unmatched right
column yields SQL NULL. Use a nullable MessagePlan field to preserve that
state. A non-nullable target yields `CFLOW_STEP_ERROR` on that row and
`orm::flow_error` from a synchronous read. A generated DTO can omit
`db_table` and use `ORM_DECLARE_MESSAGE` and `ORM_BIND_MESSAGE`. Clear
records received through `next` with the generated clear function. A
`row_result` already owns and releases its DTO.
See the [three-table transaction](tests/flow/sqlite/orm_cpp_schema_test.cpp)
and [nullable async DTO](tests/flow/sqlite/orm_cpp_message_test.cpp) tests.

#### C query and driver contract

The host stores the joins and projections in the structured SELECT plan.
This keeps filtering and pagination in the database and leaves identifier
quoting, parameter numbering and SQL size checks with each renderer. A
client-side join would require buffering multiple result sets.

```c
/* query was created for entries. */
const orm_projection_t fields[] = {
    {VSTR_LIT("accounts.account_id"), VSTR_LIT("accountId")},
    {VSTR_LIT("entries.sequence"), VSTR_LIT("sequence")},
    {VSTR_LIT("accounts.points"), VSTR_LIT("score")}
};
orm_status_t status = orm_query_join(query, ORM_JOIN_INNER, VSTR_LIT("accounts"),
                                     VSTR_LIT("entries.account"), VSTR_LIT("account_id"), &error);
if (status == ORM_STATUS_OK)
  status = orm_query_project(query, fields, 3u, &error);
if (status != ORM_STATUS_OK) consume_error(error.message);
```

`orm_query_join` accepts `ORM_JOIN_INNER` or `ORM_JOIN_LEFT`, the new table,
a qualified left column and a single right column. Each join uses one
`max_predicates` slot. `orm_query_project` replaces an empty or wildcard
SELECT list with a nonempty batch bounded by `max_columns`. Aliases must be
single identifiers unique under ASCII case folding. Call `orm_query_select_all`
to reset the list. Mixing aliased and ordinary columns returns
`ORM_STATUS_INVALID_STATE`. Each call borrows views until return and copies
all names on success. Invalid identifiers or join chains return
`ORM_STATUS_INVALID_ARGUMENT`, exhausted limits return
`ORM_STATUS_LIMIT_EXCEEDED`, and failures preserve the previous plan.

Rebuild the core and drivers together before using this feature. Plans with
`ORM_DRIVER_PLAN_ALIASED` or `ORM_DRIVER_PLAN_JOINED` provide the extended
`orm_driver_select_metadata_ops` table. Request `describe` with
`&description.meta` and the full size of `orm_driver_select_meta`. Read
`alias_at` for each aliased column and `join_at` in order for `join_count`
joins. A prefix-only request returns `ORM_STATUS_ABI_MISMATCH`. Ordinary
plans use the [current base metadata](#migrating-driver-plans). To roll back,
restore previous queries and matching binaries. No schema migration is required.

### Aggregates, GROUP BY and HAVING

Use the same projection builder for a summary. This example groups the
generated Account rows by tenant and returns one record per qualifying group.

```cpp
struct TenantStats { int tenant; int64_t samples; int64_t total; double mean; };
cmeta_reflect_value(TenantStats, "app.TenantStats",
    cmeta_field(int, tenant)
    cmeta_data_field(int64_t, samples, &cmeta_data_int64, &cmeta_type_int64)
    cmeta_data_field(int64_t, total, &cmeta_data_int64, &cmeta_type_int64)
    cmeta_field(double, mean)
);
ORM_BIND_ROW(TenantStats);

orm::publisher<TenantStats> tenant_scores(orm::connection &db) {
  return db.from<Account>()
      .where(orm::field(&Account::score) > 0)
      .group_by(&Account::tenant)
      .having(orm::count() >= 2)
      .having(orm::avg(&Account::score) >= 5.5)
      .order_by(&Account::tenant)
      .project(orm::as(&Account::tenant, &TenantStats::tenant),
               orm::as(orm::count(), &TenantStats::samples),
               orm::as(orm::sum(&Account::score), &TenantStats::total),
               orm::as(orm::avg(&Account::score), &TenantStats::mean))
      .open();
}
```

| Expression | Result member | Empty input or all NULL |
| --- | --- | --- |
| `orm::count()` | `std::int64_t` | Counts every row, including unmatched rows of a left join |
| `orm::count(member)` | `std::int64_t` | Counts only non-NULL values, zero if none |
| `orm::count_distinct(member)` | `std::int64_t` | Counts unique non-NULL values of one field, zero if none |
| `orm::min(integer_member)`, `orm::max(integer_member)` | `std::int64_t` | SQL NULL |
| `orm::min(floating_member)`, `orm::max(floating_member)` | `double` | SQL NULL |
| `orm::sum(integer_member)` | `std::int64_t` | SQL NULL |
| `orm::sum(floating_member)` | `double` | SQL NULL |
| `orm::avg(numeric_member)` | `double` | SQL NULL |

MIN, MAX, SUM and AVG take numeric members and exclude booleans. The C++
binding checks destination types at compile time. For a global aggregate
omit `group_by` and project only aggregates. An empty input produces one
global row unless HAVING rejects it.
With grouping there are no rows for missing groups. Use a nullable MessagePlan
field when an extremum, sum or average can be NULL. A non-nullable field fails decoding.
The [ScoreStats fixture](tests/flow/sqlite/settings.schema) and
[MessagePlan tests](tests/flow/sqlite/orm_cpp_message_test.cpp) demonstrate
this without a table mapping.

#### Distinct values in an aggregate

`distinct()` applies to the rows produced by the projection. When the
labels are `'a'`, `'a'`, NULL and `''`, a projection of `count(label)`
with `distinct()` still returns 3. `count(distinct label)` counts two
values because the empty string counts once and NULL contributes nothing.

The following query uses the [`Rating` mapping](tests/flow/sqlite/orm_cpp_message_test.cpp)
and the generated [`ScoreRange` message](tests/flow/sqlite/settings.schema).
When the owner has no ratings, the global aggregate returns one row.
`labels` is zero and both extrema have `orm::field_state::null`.

```cpp
auto score_range(orm::connection &db, int owner) {
  return db.from<Rating>().where(&Rating::owner, owner)
      .project(orm::as(orm::count_distinct(&Rating::label), &ScoreRange::labels),
               orm::as(orm::min(&Rating::points), &ScoreRange::lowest),
               orm::as(orm::max(&Rating::points), &ScoreRange::highest)).one();
}
```

The database determines equality for distinct values, including text
collation. All three expressions store a member pointer and can be reused
across queries. Projection and HAVING copy the resolved column names into
the query plan. A missing member or an unsupported source fails during
binding. A generated `bool8` field used in MIN or MAX raises
`ORM_STATUS_TYPE_ERROR`. An ordinary `uint8_t` remains numeric.

#### Group filters

Each `group_by(member)` adds a distinct qualified key. Each `having(expr)`
adds an AND comparison on an aggregate, including one absent from the
result. Use `==`, `!=`, `<`, `<=`, `>` or `>=` with a signed
64-bit representable integer, or a finite floating threshold for a floating
result. WHERE parameters always precede HAVING parameters. Every
`order_by` and `then_by` key must be a grouping member. An ungrouped
ordinary projection or order column fails
with `ORM_STATUS_INVALID_ARGUMENT` before execution. A failed projection
leaves earlier clauses available for correction. The normal `open()`,
`open(tx)` and `open_async(config)` operations still consume the builder.

The database computes each aggregate before pagination. The host carries
function identifiers and borrowed member references into the plan, which
owns the names and scalar thresholds. This avoids buffering source rows in
CFlow or embedding SQL fragments in member names. The PostgreSQL renderer
requests bigint and double precision results for the corresponding token
readers. MySQL uses floating inputs for AVG and floating SUM. Its cursor
copies a per-column marker before releasing the plan and checks exact
integer SUM decimal bytes against the signed 64-bit range. Ordinary decimal
columns keep their text representation. Out-of-range integer sums fail
during execution. Floating aggregates have database-specific rounding.

#### C aggregate plan

Build keys and filters before the SELECT list. The function array is parallel
to the projection array. An empty source is valid only for `ORM_AGG_COUNT_ALL`.

```c
const orm_projection_t fields[] = {
    {VSTR_LIT("accounts.tenant"), VSTR_LIT("tenant")},
    {{0}, VSTR_LIT("samples")},
    {VSTR_LIT("accounts.points"), VSTR_LIT("total")},
    {VSTR_LIT("accounts.points"), VSTR_LIT("mean")}
};
const orm_aggregate_t functions[] = {
    ORM_AGG_NONE, ORM_AGG_COUNT_ALL, ORM_AGG_SUM_INT64, ORM_AGG_AVG
};
orm_status_t status = orm_query_group_by(query, VSTR_LIT("accounts.tenant"), &error);
if (status == ORM_STATUS_OK)
  status = orm_query_having(query, ORM_AGG_COUNT_ALL, (vstr){0},
                            ORM_COMPARE_GREATER_EQUAL, orm_i64(2), &error);
if (status == ORM_STATUS_OK)
  status = orm_query_project_aggregates(query, fields, functions, 4, &error);
if (status != ORM_STATUS_OK) consume_error(error.message);
```

Use `ORM_AGG_COUNT` for a named column and `ORM_AGG_COUNT_DISTINCT` for a
single distinct column. Choose `ORM_AGG_MIN_INT64` or `ORM_AGG_MAX_INT64`
for integers and `ORM_AGG_MIN_DOUBLE` or `ORM_AGG_MAX_DOUBLE` for floating
columns in both projection and HAVING. The caller supplies the type for
physical columns. A missing required column or a floating threshold on an
integer result returns `ORM_STATUS_INVALID_ARGUMENT`.

All arrays and views are borrowed until return. Grouping keys and
result columns are each bounded by `max_columns`. JOIN, WHERE and HAVING
share `max_predicates`. The rendered query still enforces `max_parameters`
and `max_query_bytes`. Limit errors return `ORM_STATUS_LIMIT_EXCEEDED`.
Invalid clause order returns `ORM_STATUS_INVALID_STATE`. A non-finite
HAVING threshold returns `ORM_STATUS_OUT_OF_RANGE`. `orm_query_select_all`
clears projection, grouping and HAVING together.

Aggregate plans use `ORM_DRIVER_PLAN_AGGREGATED` and require the complete
`orm_driver_aggregate_meta` output and `orm_driver_aggregate_ops` table.
Read `function_at` for every result, `group_at` for each key and `having_at`
for each comparison. A shorter describe request returns
`ORM_STATUS_ABI_MISMATCH`. Deploy the matching core and plugins together.

The new functions extend the existing `orm_aggregate_t` values without
changing plan layouts or exported symbols. Keeping a single function
identifier for each typed result lets the backend apply the same SQL
expression in HAVING and projection. It also avoids buffering input rows
or maintaining a set of values in C++. Older in-tree cores and drivers
reject unknown identifiers with `ORM_STATUS_INVALID_ARGUMENT`. Rebuild both
before using these functions. To roll back, switch those queries to
parameterized SQL with matching DTO aliases and restore the prior binaries.
No stored data changes are required.

### Grouped SELECT plans

The expression is passed through the structured plan so the driver controls
identifier quoting, placeholder numbering and SQL limits. Applying a filter
in CFlow would move it after SQL ordering and pagination. Generating raw SQL
in C++ would duplicate those dialect rules.

The C entry point `orm_query_where_group(query, terms, count, error)` accepts
an array of `orm_condition_t` borrowed until return. For example, these terms
add `(points >= 90 OR person_id = 7)` to a SELECT. Values remain bound parameters.

```c
const orm_condition_t terms[] = {
    {VSTR_LIT("points"), ORM_COMPARE_GREATER_EQUAL, orm_i64(90), {0, 1, 0}},
    {VSTR_LIT("person_id"), ORM_COMPARE_EQUAL, orm_i64(7), {1, 0, 1}}
};
orm_status_t status = orm_query_where_group(query, terms, 2u, &error);
if (status != ORM_STATUS_OK) consume_error(error.message);
```

The three group fields specify the preceding connector (0 for AND, 1 for
OR), opening parentheses before the column and closing parentheses after
the comparison. OR requires an already open group. Groups must balance
within each call, with at most `count - 1` pairs for a nonempty input.
The host checks the expression before copying it and rolls back all new
predicates and parameter charges on failure. Malformed groups return
`ORM_STATUS_INVALID_ARGUMENT`. Non-SELECT plans return `ORM_STATUS_INVALID_STATE`.
Existing predicate, parameter and query size limits still apply.

Grouped SELECTs set `ORM_DRIVER_PLAN_GROUPED` in the plan flags. A driver
handling this flag must request each predicate using the `predicate` prefix
of `orm_driver_grouped_predicate` with the full structure size. The driver
bridge validates the size and group balance. A prefix-only request fails
with `ORM_STATUS_ABI_MISMATCH`. Existing ungrouped plans keep their previous
flags, predicate layout and reserved fields. Rebuild the core and drivers
together before using OR. To roll back, remove grouped calls and deploy the
previous matching binaries. No database changes are involved.

### Arithmetic assignments

On a borrowed UPDATE handle, call `orm_query_adjust(query, column, operation,
amount, error)` with `ORM_ASSIGN_ADD` or `ORM_ASSIGN_SUBTRACT`. Use
`orm_query_set` for replacement. The core copies the unqualified column
and numeric value, then returns `ORM_STATUS_OK`. Stop on the first error.

```c
orm_status_t status = orm_query_where(query, VSTR_LIT("id"), ORM_COMPARE_EQUAL,
                                     orm_i64(product_id), &error);
if (status == ORM_STATUS_OK)
  status = orm_query_adjust(query, VSTR_LIT("in_stock"), ORM_ASSIGN_SUBTRACT,
                            orm_i64(quantity), &error);
if (status == ORM_STATUS_OK)
  status = orm_query_where(query, VSTR_LIT("in_stock"), ORM_COMPARE_GREATER_EQUAL,
                           orm_i64(quantity), &error);
```

Check `status` before [opening the command](#command-publisher). The
[C++ rules](#guarded-arithmetic-updates) also apply to C. An unknown operation
or `ORM_ASSIGN_SET` passed to `adjust` returns `ORM_STATUS_INVALID_ARGUMENT`.
NULL returns `ORM_STATUS_NULL_VALUE`. Boolean, text and blob amounts return
`ORM_STATUS_TYPE_ERROR`.

An UPDATE with at least one relative assignment sets
`ORM_DRIVER_PLAN_ARITHMETIC`. For **every** assignment in that plan, initialize
`orm_driver_adjustment.assignment.header` with the full structure size and
Driver ABI, then pass the address of the `assignment` prefix to `assignment_at`.
Ordinary entries carry `ORM_ASSIGN_SET`. The reserved field must be zero.
Prefix-only reads fail with `ORM_STATUS_ABI_MISMATCH`, preventing a driver
from interpreting a subtraction as replacement. The driver bridge checks
the flag, operations, operands and duplicate targets before rendering SQL.
Plans with only ordinary assignments retain the original layout. This keeps
one ordered assignment list and the existing bind and size limits. Drivers
never receive an application-provided SQL expression through this API.

## Execution model

The C++ API and the C API share a query plan. Drivers publish a row-local
CSerde reader, DataBind decodes it into an owning CMeta value, and CFlow
demand controls cursor advancement. For dynamic results, `orm_query_execute`
and `orm_query_start_async_result` produce bounded `orm_result_t` snapshots.
Cell views borrow the snapshot until `orm_result_destroy`.

```text
C query plan
  -> database cursor
  -> CSerde row reader
  -> DataBind typed value
  -> CFlow Publisher / Graph / Subscriber
```

Row queries use `orm_query_open_flow`. Mutating or DDL queries use
`orm_query_open_command_flow`, which emits one `orm_command_result_t` with
`CFLOW_STEP_VALUE_AND_DONE`. Opening a Publisher does not execute a command;
execution begins on the first unit of demand.

The typed path reads from the active cursor without building a second result
matrix. PostgreSQL uses libpq single-row mode, SQLite advances the prepared
statement, and MySQL advances its native result cursor.

Each backend selects CSerde token kinds from its own native metadata. DataBind
does not guess numeric or boolean values from arbitrary strings. PostgreSQL
uses field OIDs. A malformed declared scalar fails the Publisher. See
[Boolean columns](#boolean-columns) for the typed integer conversion.

## C API

Import the installed `turbo_orm` Slate package, include `orm.h` or
`orm_runtime.h`, and add `turbo_orm` to the application's dependencies. The generic shared core owns query
planning, result/Publisher plumbing and the canonical Driver runtime.
Database-native dependencies stay in Driver modules rather than the generic
core.

New connections use an explicit `orm_runtime_t` and an explicitly supplied
Driver module path. Driver deployment is independent of the core library.
The installed TurboDB SDK provides `turbo_orm` and `orm_cpp`.

### Plugin architecture and ownership

The runtime uses the installed `Salts::Plugin` implementation and its current ABI
contract. `SALTS_ROOT` and `SALTS_UTILS_ROOT` in the selected user preset select
the SDKs. The build requires both `Salts::Plugin` and `Salts::PluginABI`; it does
not compile a private copy of the loader. `Orm::DriverABI` publishes the ORM
driver headers and their `Salts::PluginABI`, Core, CFlow and CSerde dependencies.
It does not link the host loader or a native database library.

`CMETA_PLUGIN_ABI_VERSION` selects the exact admission epoch, including the CMeta
reflection layouts exposed by exports. The source SDK follows the installed Salts
epoch; the host rejects mismatched modules before consuming their descriptors. There is no cross-epoch
negotiation, retry or compatibility path. Rebuild the host and all modules with
the same current Salts SDK, then deploy them together after active leases drain.
Clean compiled objects when upgrading the SDK epoch; an incremental relink can
retain descriptors compiled with the previous CMeta layout.
An admission failure leaves the runtime registration unchanged. Rollback requires
reverting and rebuilding the whole host/module deployment; do not mix epochs.
This cutover uses the existing loader and ownership architecture, avoiding a
second layout adapter or an alternate SDK lookup. Validate it with the C/C++
interface, real-module admission, registry race and database plugin tests.

#### Unified ORM ABI

The reissued 0.1.18 SDK defines **`TURBODB_ABI_VERSION` as 1** in
[`<turbodb/types.h>`](types.h). Use this value for ORM application and
runtime configuration, driver operation tables, storage capabilities, the
`TurboDb.Driver` contract and the SQLite maintenance extension. CMeta
Plugin admission and the separate dbtools schema interface keep their own
versions. Compare the loaded core with the headers before creating objects.

```c
if (orm_c_abi_version() != TURBODB_ABI_VERSION)
    return ORM_STATUS_ABI_MISMATCH;
```

The original 0.1.18 artifacts used application ABI 4, driver ABI 3 and
driver contract 5. Tracking these independently allowed partial upgrades,
but TurboDB ships one tested set of headers, core and plugins. A breaking
change at any ORM boundary now requires a single version bump and a
coordinated rebuild. Replace the former ORM version macros with
`TURBODB_ABI_VERSION`. Keep the actual structure sizes and the complete
`orm_driver_connection_ops` table, including the nullable `open_async_cursor`
callback. The loader still checks the reflected CMeta interface, so a
historical single-method driver with contract number 1 also fails admission.
An incompatible driver contract or interface returns `ORM_STATUS_ABI_MISMATCH`.

Discard cached archives of the original 0.1.18 release and verify the
replacement manifest and SHA-256 digests. Rebuild the application, core
and all plugins together. To roll back, restore the entire previous SDK
and matching binaries. Database contents are unaffected.

#### Driver type names after 0.1.17

Driver SDK types now have a single spelling for each layout. Remove the
numeric suffix from driver struct tags, typedefs and forward declarations.
For example, use `orm_driver_connection`, `orm_driver_connection_ops` and
`orm_driver_plan_view`. Both former interface aliases map to
`orm_driver_interface`, and both vtable aliases map to
`orm_driver_interface_vtable`. These are the CMeta-generated `TurboDb_Driver`
and `TurboDb_Driver_vtable` types. No legacy typedefs are provided.

This is a source change for driver authors. Structure layouts, calling
conventions and CMeta identity atoms are unchanged. Reflection displays
the new C type names. Use the ABI and contract constants for validation.
The ABI checks the structures exchanged with the host, while the contract
identifies the interface published by a plugin. Both use the same version.
Rebuild any C++ code that exposes the renamed
types in its own signatures. To roll back, restore the previous source and
SDK together. Application queries and stored data need no migration.

The shared library no longer exports the private `orm_connect_with_factory_v1`
symbol. Programs that linked it must publish the custom backend as a
`TurboDb.Driver` plugin, load it with `orm_runtime_load_driver` and connect
with `orm_runtime_connect`. Relink those programs before deploying the new core.

#### Migrating driver plans

The [plan metadata](include/orm/orm_driver_plan.h) now carries an ordered
list and a DISTINCT flag. Keeping a separate first-key callback would
require two ways to read the same list. Client-side sorting or deduplication
would require reading beyond the requested page and buffering rows.
The driver renders both clauses in SQL before LIMIT and OFFSET.

* Use `orm_driver_plan_meta` and `orm_driver_plan_metadata_ops`.
  Read `ORM_DRIVER_PLAN_DISTINCT` from `flags` and validate `order_count`
  against `max_columns`. Both apply only to SELECT.
* Replace the single `ordering` callback and `present` field with
  `order_at(context, index, out, error)`. Initialize the header of
  `orm_driver_ordering` and read indices from zero to `order_count - 1`.
  Zero keys require no callback. Invalid indices return `ORM_STATUS_OUT_OF_RANGE`.
  Names borrow the frozen plan during execution. The backend bridge owns a
  copy and releases the entire list on failure.
* Rebuild callers using the new query methods against the matching core.
  To roll back, express these queries in parameterized SQL and restore
  the previous application, core and plugin set together. No schema or
  stored data changes are needed.

| Boundary | Responsibility |
| --- | --- |
| `src/abi` | Public C handles, plans, results and retained ownership |
| `src/flow` | Demand, cancellation, typed row decoding and command Publishers |
| `src/driver` | Driver contract validation and plan/backend adapters |
| `src/runtime/orm_runtime.c` | Runtime budgets, references and shutdown state |
| `src/runtime/orm_runtime_plugin.c` | Driver admission, metadata snapshots and extension leases |
| `src/runtime/orm_runtime_connection.c` | Leased connections, cursors and transactions |
| `src/sql` | Database-independent SQL rendering |
| `drivers/<database>` | One native backend and its Slate plugin target |
| `drivers/tests` | Driver contracts, plugin fixtures and per-database tests |
| `../drivers/mysql` | Standalone `TurboDB::MySQL` client library |
| `driver-sdk` | The source-tree `Orm::DriverABI` target |

Module manifests declare their sources.
`orm/module.json` builds the generic core, C++ facade and driver ABI, then
registers the ORM tests and concrete adapters under `orm/backends/`.
The `orm/backends/` dispatcher builds SQLite, PostgreSQL and MySQL
from their own directories, followed by driver tests in `orm/backends/tests/`.
Native MySQL code belongs to the root `drivers/mysql/` library; its ORM adapter is in
`orm/backends/drivers/mysql/`. The shared schema ABI remains under `drivers/schema/`
because independent database tools also consume it.
The shared core owns no native database dependency; each plugin owns its
native SDK links and install rule.
The private test core recompiles the production target's source selection with
the test ABI, so splitting a production module cannot silently drop it from
ownership tests. Unit/integration tests and E2E tests retain separate switches
and database directories.

Salts owns module identity, generation checks, lifecycle and leases. The ORM
stores a bounded index of admitted drivers plus copied metadata, rather than a
second module registry. Admission is serialized and validates the manifest ID,
`TurboDb.Driver` contract version and CMeta shape before publishing a slot.
All metadata copies occur while the admission lease is valid. A stored binding
is borrowed; invoking it requires a new live lease.

A connection retains a runtime dependent and a plugin lease. Cursors,
transactions and Publishers retain the connection through the existing owner
protocol. Destruction releases native resources first, then the plugin lease,
then the runtime dependent. Extension handles similarly retain a lease until
explicit release. Runtime counters and transitions use the runtime mutex;
plugin callbacks execute outside that lock. Limits remain in
`orm_runtime_config_t`; exhaustion returns the existing limit or busy status.

Shutdown stops admission and processes plugins in reverse registration order:
request stop, poll quiescence, unload. Active or pending operations return
`ORM_STATUS_BUSY`. A quiescing plugin leaves shutdown resumable; a cleanup
failure quarantines the runtime under the existing error callback policy.

This separation replaces the monolithic runtime without introducing another
loader or a new connection protocol. Keeping the monolith would preserve the
same coupling between control state and cursor execution; splitting into
separate public libraries would add ABI and deployment changes unnecessarily.
The chosen internal boundaries add no per-row dispatch or allocation. Existing
runtime APIs, module filenames, contract versions and caller-blocking
execution semantics remain unchanged. PostgreSQL connections use the runtime
plugin; the direct connector compatibility component has been removed.

Consumers rebuild against the installed SDKs. Applications using the removed
PostgreSQL direct connector must load the PostgreSQL plugin and connect through
`orm_runtime_connect`; database formats do not change. A rollback restores the previous
source layout and matching SDK installation together. Verification uses the
runtime registry/race tests, SQLite/PostgreSQL plugin tests, ownership tests and
the independent PostgreSQL E2E build. Live E2E execution additionally requires
the database environment described below.


### 客户端按需使用驱动

构建端提供完整的三个驱动。Slate 客户端依赖 `turbo_orm` 或 `orm_cpp`，只部署
并显式加载需要的插件。一个 runtime 可以加载多个驱动；未加载的驱动不连接、
不初始化，也不要求客户端链接其原生数据库库。选定插件使用的原生运行库仍需
由客户端部署环境提供。

Slate 的 `runtime` 安装组件会随选定驱动部署所需的共享库。
例如，`slate install --preset release --target turbodb_driver_sqlite --components runtime`
安装 SQLite 驱动及其运行依赖。PostgreSQL 和 MySQL 分别使用
`turbodb_driver_postgresql` 和 `turbodb_driver_mysql` 目标。

本次目录调整将具体 ORM 驱动和驱动测试归入 `orm/backends/`，公共契约与通用
适配代码仍由 ORM 核心维护。根目录 `drivers/` 只保留 dbtools 也使用的共享
schema 能力；拆成独立仓库或新公共库会引入当前不需要的版本与发布边界。
模块清单与对应源码、fixture 一起维护。验证覆盖三个插件的构建、单驱动加载、
多驱动共存、核心 DLL 的直接依赖及数据库 E2E。

### Runtime-loaded Drivers

SQLite, PostgreSQL and MySQL ORM adapters are explicit `TurboDb.Driver` Plugin modules.
The application loads an exact module path into an `orm_runtime_t`, then
connects by the canonical Plugin manifest ID. Runtime loading does not scan
directories, infer aliases, retry older ABIs, or fall back to a built-in
backend.

```c
#include <orm_runtime.h>

orm_runtime_config_t runtime_config;
orm_driver_load_config_t load = {0};
orm_runtime_t *runtime = NULL;

orm_runtime_config_init(&runtime_config);
orm_runtime_create(&runtime_config, &runtime, &error);

load.struct_size = sizeof(load);
load.abi_version = TURBODB_ABI_VERSION;
load.module_path = VSTR_LIT("/absolute/path/to/turbodb_driver_sqlite");
load.expected_driver_id = VSTR_LIT("sqlite");
orm_runtime_load_driver(runtime, &load, &error);

orm_config(&config);
config.driver = VSTR_LIT("sqlite");
/* configure filename/options */
orm_runtime_connect(runtime, &config, &connection, &error);

/* destroy all Publishers/queries/transactions, then disconnect first */
orm_disconnect(connection);
orm_runtime_close(runtime, &error);
orm_runtime_release(runtime);
```

The Driver keeps its Plugin lease while connection-owned native work is live.

### Connection state

`orm_connection_check(connection, error)` reads the local state of a held
connection. Keep one caller reference for the duration of the call. The
function borrows the handle, takes no additional reference and never calls
the driver. Pass an initialized `orm_error_t` for a diagnostic or `NULL`
for the status alone.

```c
orm_error_t error;
orm_error_init(&error);
orm_status_t status = orm_connection_check(connection, &error);
if (status != ORM_STATUS_OK) consume_error(error.message);
```

| Result | Meaning |
| --- | --- |
| `ORM_STATUS_OK` | The connection is open with no recorded terminal failure. |
| `ORM_STATUS_INVALID_ARGUMENT` | The connection argument is NULL. |
| `ORM_STATUS_INVALID_STATE` | The connection is closing or closed, or the core recorded connection loss, an uncertain commit or a cleanup failure. |

The check takes a snapshot under the same lock used to admit new work.
It sends no SQL and cannot detect an unreported disconnect. An open
connection can be busy or at its dependent limit. The next operation
still performs its own admission checks. For example, when an outstanding
query prevents `orm_connection_close` from closing an otherwise healthy
connection, the close returns `ORM_STATUS_BUSY` and the check returns
`ORM_STATUS_OK`. Keep the original error from a failed operation for
diagnosis and reconcile an uncertain commit before starting new work.

### Transaction state

`orm_transaction_check(transaction, connection, error)` reads the core's
state for the pair. Keep a caller reference to each handle throughout
the call. Both are borrowed. Pass an initialized `orm_error_t` or `NULL`.

```c
orm_error_t error;
orm_error_init(&error);
orm_status_t status = orm_transaction_check(tx, connection, &error);
if (status != ORM_STATUS_OK) consume_error(error.message);
```

| Result | Meaning |
| --- | --- |
| `ORM_STATUS_OK` | The core records an active transaction on this open connection. |
| `ORM_STATUS_INVALID_ARGUMENT` | Either handle is NULL. |
| `ORM_STATUS_INVALID_STATE` | The transaction belongs to another connection, the connection is closed or failed, or the transaction has ended or is closing. |
| `ORM_STATUS_BUSY` | A commit, rollback or savepoint operation is in progress on this transaction. |

The core takes the connection lock before the transaction lock, as it
does for checked close. The check reserves no execution slot and calls
no driver. An outstanding Publisher or a full dependent budget can still
prevent a subsequent operation. Each statement performs its own admission.
The snapshot cannot see an unreported server failure or a driver-local
rollback awaiting acknowledgement. See [transaction isolation and
failure](#transaction-isolation-and-failure) for cleanup after a failed statement.

### Typed row Publisher

Typed row execution requires a `cmeta_data_desc`. Use a generated DataBind
binding or a complete CMeta value declaration. DataBind matches field names
against driver row keys. The following synchronous loop assumes that
`my_row_data()` describes a native value with CMeta destruction support.

```c
orm_query_t *query = NULL;
orm_flow_config_t flow_config;
cflow_publisher publisher = {0};
my_row row = {0};
cflow_step step;

orm_flow_config(&flow_config, my_row_data());
if (orm_query_create(connection, VSTR_LIT("person"), &query, &error) != ORM_STATUS_OK ||
    orm_query_add_column(query, VSTR_LIT("id"), &error) != ORM_STATUS_OK ||
    orm_query_add_column(query, VSTR_LIT("name"), &error) != ORM_STATUS_OK ||
    orm_query_distinct(query, &error) != ORM_STATUS_OK ||
    orm_query_order_by(query, VSTR_LIT("name"), ORM_ORDER_ASCENDING, &error) != ORM_STATUS_OK ||
    orm_query_then_by(query, VSTR_LIT("id"), ORM_ORDER_ASCENDING, &error) != ORM_STATUS_OK ||
    orm_query_open_flow(query, &flow_config, &publisher, &error) != ORM_STATUS_OK) {
  consume_error(error.message);
} else {
  for (;;) {
    step = cflow_publisher_resume(&publisher, NULL, &row);
    if (step.kind == CFLOW_STEP_DONE) break;
    if (step.kind != CFLOW_STEP_VALUE && step.kind != CFLOW_STEP_VALUE_AND_DONE) {
      consume_error(step.kind == CFLOW_STEP_ERROR ? step.error : "unexpected WAIT");
      break;
    }
    consume_row(&row);
    cmeta_data_value_destroy(flow_config.row_shape, &row);
    if (step.kind == CFLOW_STEP_VALUE_AND_DONE) break;
  }
  cflow_publisher_destroy(&publisher);
}
orm_query_destroy(query);
```

For graph execution, move the Publisher into a `cflow_subscription` and request
bounded downstream demand. Direct `cflow_publisher_resume` is useful for
synchronous adapters and tests; it does not replace scheduler-driven execution
for Publishers that can return `CFLOW_STEP_WAIT`.

### Command Publisher

For `orm_update` and `orm_delete`, supply a filter through `orm_query_where`
or `orm_query_where_key`, or call `orm_query_all_rows(command, &error)` for an
intentional [whole-table write](#update-and-delete-scope). The function
borrows the query and returns `ORM_STATUS_OK` on success. It follows the same
mutation rules as other builders, including `ORM_STATUS_BUSY` while a
Publisher holds the query. Check each return status before continuing.

`orm_query_open_command_flow` and `orm_query_execute`, including their
transaction variants, reject missing scope with `ORM_STATUS_INVALID_STATE`.
No Publisher or result is produced. The caller retains the query and any
transaction. An INSERT needs no scope. For relative updates see
[`orm_query_adjust`](#arithmetic-assignments).

```c
orm_query_t *command = NULL;
cflow_publisher publisher = {0};
orm_command_result_t result = ORM_COMMAND_RESULT_INIT;

orm_insert(connection, VSTR_LIT("person"), &command, &error);
orm_query_set(command, VSTR_LIT("id"), orm_i64(7), &error);
orm_query_set(command, VSTR_LIT("name"), orm_text_v(VSTR_LIT("Alice")), &error);

if (orm_query_open_command_flow(command, &publisher, &error) == ORM_STATUS_OK) {
  cflow_step step = cflow_publisher_resume(&publisher, NULL, &result);
  if (step.kind == CFLOW_STEP_VALUE_AND_DONE) {
    observe_affected_rows(result.affected_rows);
  }
  cflow_publisher_destroy(&publisher);
}
orm_query_destroy(command);
```

Cancelling or destroying a command Publisher before demand prevents execution.
After demand begins, backend-specific uncertainty rules apply.

### Ownership and limits

- `out_publisher` must be zero-initialized and unoccupied.
- A successful open transfers the driver cursor to the Publisher.
- The Publisher holds its query, connection and any transaction through native
  cleanup. The row descriptor and reachable metadata are borrowed.
- Each successfully moved cursor is destroyed exactly once by Publisher teardown.
- Row token views expire before the next cursor advance. DataBind output is an
  owning value governed by its CMeta traits.
- The driver enforces `max_result_rows`, `max_result_bytes` and `max_columns`.
  Ordinary native decoding bounds each owned string or byte buffer by
  `max_buffer_bytes`. Both native and object MessagePlans charge the sum of
  owned payload bytes per row against that limit. Zero permits empty payloads
  only. A failed decode publishes no row and terminates the Publisher.
- Errors are fail-fast; there is no schema-less or eager fallback.

## Backends

| Driver | Structured parameter | OFFSET without LIMIT | Boolean parameter and typical result |
| --- | --- | --- | --- |
| [SQLite](backends/sqlite/backend.c) | `?1`, `?2` | `limit -1 offset n` | Binds 0 or 1, reads INTEGER |
| [PostgreSQL](backends/postgresql/backend.c) | `$1`, `$2` | `offset n` | Sends `true` or `false`, reads Boolean for OID 16 |
| [MySQL](backends/mysql/backend.c) | `?` | `limit 18446744073709551615 offset n` | Sends TINY, reads signed or unsigned integers for TINYINT |

All three render equality and inequality against NULL as `IS NULL` and
`IS NOT NULL` without consuming a parameter. The [shared SQL renderer](src/sql/orm_sql_render.c)
and [MySQL renderer](src/sql/orm_mysql_render.c) own these dialect choices.
See [isolation levels](#transaction-isolation-and-failure) and
[generated keys](#generated-keys-and-upserts) for transaction and write behavior.

The query plan preserves the storage kind of a zero-length parameter.
The drivers encode the following inputs separately.

| C++ input | SQLite binding | PostgreSQL libpq parameter | MySQL prepared statement |
| --- | --- | --- | --- |
| `nullptr` or `orm_null()` | SQL NULL | Null pointer | NULL bitmap bit set |
| `""` or `std::string_view{}` | TEXT, zero bytes | Empty string | VAR_STRING, length zero |
| `orm_blob_t{nullptr, 0}` | BLOB, zero bytes | `\x` for empty bytea | BLOB, length zero |

Use a nullable [MessagePlan field](#messageplan-models) to preserve SQL
NULL on a typed read. An empty buffer is a present value.

See [text parameters and SQL NULL](#text-parameters-and-sql-null) for
the C++ rules for C strings and Salts text buffers.

- SQLite supports row and command Publishers, explicit transactions and
  savepoints. Unsigned parameters must fit in `INT64_MAX`.
  SQLite would store a bound NaN as SQL NULL. Its ORM driver
  rejects that parameter with `ORM_STATUS_OUT_OF_RANGE` when binding the
  statement. A command Publisher reports the failure on demand. Bind
  `orm_null()` explicitly to write SQL NULL.
- PostgreSQL uses libpq single-row mode and parses affected row counts.
  It supports explicit transactions and savepoints. Bound doubles must be
  finite. The [parameter encoder](backends/postgresql/backend.c) and
  [decimal reader](src/flow/orm_text_token.c) use the C numeric locale.
  For example, `1.25` keeps its decimal point even when the application
  displays it as `1,25`. Text parameters cannot contain NUL. Use bytea
  for arbitrary bytes. Field OIDs select supported scalar token kinds.
  The cursor preserves arbitrary-precision and unknown values as text.
- MySQL uses prepared statements and a binary result cursor. The
  [row reader](../drivers/mysql/row_reader.c) preserves integer signedness.
  Text and binary columns retain their explicit lengths.

MongoDB and Redis are intentionally not ORM backends: they do not implement the
SQL contract expected by this layer. Use the independently selectable
`TurboDB::Redis` client and its Redis-native APIs for Redis workloads.

Backend options are validated at connection creation. Unknown options are
rejected instead of silently enabling a fallback.

### Composite keys

Composite keys are expressed as one atomic, bounded batch:

```c
const orm_key_part_t key[] = {
    {VSTR_LIT("domain_id"), orm_text_v(VSTR_LIT("domain-a"))},
    {VSTR_LIT("user_id"), orm_text_v(VSTR_LIT("user-a"))},
    {VSTR_LIT("group_id"), orm_text_v(VSTR_LIT("group-a"))}};

orm_query_where_key(query, key, 3u, &error);
```

The call copies column names and text/blob payloads. The input array and its
borrowed views may expire after the call; an invalid part leaves the query plan
unchanged.

## Build and test

The root Slate graph builds the generic ORM and its SQLite, PostgreSQL and
MySQL plugins. Use the matching SDK roots from the root build instructions.

The TidesDB ORM plugin and its `orm_tidesdb.h` maintenance interface have been
removed. The `tidessql/` server/storage sources are outside the current root
build graph. Applications using the removed driver
must switch to the [TidesSQL SDK](../tidessql/readme.md) or connect through the
MySQL driver to `tidessqld`. Existing database files and storage formats are
unchanged. Storage, WAL fault and concurrency tests live in
`tidessql/tests/storage/`; plugin-specific tests have been removed. To roll back,
restore the plugin, header and test registrations together from the preceding
revision with its matching build graph and SDK set.

The root `drivers/mysql/` directory provides the standalone `TurboDB::MySQL` static
client and installed headers, without ORM dependencies. `orm/backends/drivers/mysql/`
owns the `orm_mysql_driver` MODULE and links that client; its output remains
`turbodb_driver_mysql`. Both belong to the root build graph.
Native API tests live in `drivers/mysql/tests/`; ORM contract and integration tests
remain under `orm/tests/`. See [MySQL client boundaries](../drivers/mysql/readme.md).

```sh
slate build --preset tests
slate test --preset tests --label local --filter orm_
```

ORM and backend suites are registered in `orm/tests/` and `orm/backends/tests/`.
The `e2e` label selects the external database tests.
The ORM tests use `TURBODB_ORM_PGSQL_TEST_CONNINFO`; the dbtools test uses
`TURBODB_DBTOOLS_PG_TEST_CONNINFO`. Use disposable test databases because these
tests create and remove test tables.

```powershell
$env:TURBODB_ORM_PGSQL_TEST_CONNINFO = 'host=127.0.0.1 port=5432 dbname=turbodb user=turbodb password=...'
$env:TURBODB_DBTOOLS_PG_TEST_CONNINFO = $env:TURBODB_ORM_PGSQL_TEST_CONNINFO
slate test --preset tests --label e2e --filter postgres
```

Use `--label e2e --filter dbtool_postgresql_live_test` for the dbtools case.

The PostgreSQL and MySQL plugin tests exercise the same
[guarded UPDATE](tests/support/guarded_update.h) through the loaded driver.
They combine a text assignment with arithmetic, debit the entire balance,
check that a further debit affects zero rows, read back the result, roll back
and verify the original balance. PostgreSQL uses a three-column key.

For `orm_mysql_driver_live`, use two fresh databases and the TLS environment
variables in the [CI fixture](../.github/ci/mysql-live.sh). Use the actual
forwarded port and CA when connecting through SSH. The driver test commits
changes in both databases, so provision the initial data again for a new run.
The separate `orm_mysql_live` native session test also needs the following
fixture in database A. Apply this **once** to the fresh CI schema.

```sql
ALTER TABLE m3_probe ADD u BIGINT UNSIGNED, ADD txt VARCHAR(64), ADD decv DECIMAL(9,2);
UPDATE m3_probe SET u=18446744073709551615, txt='hello', decv=123.45 WHERE s=-42;
CREATE TABLE m4_command(s BIGINT PRIMARY KEY, txt VARCHAR(64) NOT NULL) ENGINE=InnoDB;
INSERT INTO m4_command VALUES(-7,'seed');
CREATE TABLE m4_txn(s BIGINT PRIMARY KEY, txt VARCHAR(64) NOT NULL) ENGINE=InnoDB;
INSERT INTO m4_txn VALUES(-9,'seed');
CREATE TABLE m5_disconnect(id BIGINT PRIMARY KEY, n BIGINT NOT NULL) ENGINE=InnoDB;
INSERT INTO m5_disconnect VALUES(1,0);
CREATE TABLE m4_commit_unknown(s BIGINT PRIMARY KEY, n BIGINT NOT NULL) ENGINE=InnoDB;
INSERT INTO m4_commit_unknown VALUES(-11,0);
```

Use an administrative connection to prepare the disposable schema.
The [dbtools MySQL test](../dbtools/readme.md#mysql) additionally
needs a TLS connection configuration and CREATE TEMPORARY TABLES on its test database.

The cursor and Publisher lifecycle tests use TinyTest; driver boundary tests use
TinyMock where a native server is unnecessary.

Stream/Reactive 管道、MySQL/PostgreSQL 原生异步与 SQLite 后台行查询的 API、调度、
背压与关闭约束见 [Stream / Async](stream-async.md)。
